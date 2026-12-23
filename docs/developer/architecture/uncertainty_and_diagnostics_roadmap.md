# Propagated Uncertainty & Diagnostics — 5-Level Strategy/Variant Roadmap

> **Status:** Active implementation plan for [Uncertainty Quantification & Pre-Analytical Diagnostics](../../concepts/uncertainty_and_diagnostics.qmd) and [Uncertainty Quantification, Experimental Gotchas, & Diagnostics](experimental_gotchas_and_uncertainty.qmd), co-scheduled alongside [Entity & Lineage System v2 (`Steps 5.4a–5.4e` & `Phase 6`)](../Entity/entity_lineage_v2_roadmap.md) and [`ShadowOracle` v2 (`Phases S4–S5`)](../Entity/shadow_oracle_v2_roadmap.md).  
> **Completed Foundation (`Archived` in [entity_lineage_v2_completed.md](../Entity/entity_lineage_v2_completed.md)):**
> - [x] **Entity Track A (`Phases 0–3`), Track B `Phase 4` + `Steps 5.1–5.3`, & `ShadowOracle` v2 (`Phases S1–S3`: `23 / 23` `CommandRegistry` completeness + `ICommandObserver`)** — `12 B` `EntitySlot` arena, `ContainerIdentity` + `bindDetachedPreview`, `IPayloadProvider` & `OverlayPayloadProvider`, `LazyEntityIdIndex`, `<= 4 KB` CoW views (`withTimeFrame`), compact `IndexMappings` + `CouplingStencil`, bipartite `ProvenanceDag` `OpNode` arena (`EntityRegistry::findProducerOp`, `OpInputKind`, `mapping_input_slot`, `merkle_hash`), batched `TypedParamExecutor::executeBatch`, `CloneData` + `CopyByEntityIds`, and Mermaid/DOT/JSON DAG exporters.
> - [x] **Tier-2 `Diagnostics/Sampling/` (`SobolSequence`, `ParameterPerturbation`, `TransformSensitivityRegistry`)** — Live in `src/Diagnostics/Sampling/` above Tier-0 `FieldAnnotations` & intrinsic `FieldTypes.hpp` (`SampleRateHz`, `PositiveDouble`, `ChannelIndex`, `RandomSeed`).
> - [x] **Tier-1 3D `TensorData` (`ArmadilloTensorStorage` `arma::fcube`)** — Live in `src/DataObjects/Tensors/TensorData.hpp` (`TensorData::createFromArmadillo(arma::fcube, axes)` mapping `arma::fcube(N_rows, C_features, K_slices)` to shape `[K_slices, N_rows, C_features]`).
> - [x] **Command Observer `Phases C1–C4` ([command_observer_roadmap.md](../Commands/command_observer_roadmap.md))** — Implemented; widget migration tracked in [Widget Command Routing `Phases W1–W4`](../Commands/widget_command_routing_roadmap.md).  
> **Active First Working Draft (`🟢 Level 1 — Zero Conflict With Entity 5.4 / ShadowOracle S4 / Widget Routing`):** **Level 1 (Cross-Step Propagation With Two Strategies)** — introduces the lean `TensorData`-backed `PropagatedUncertainty` variant (`IntervalTensor` + `EnsembleTensor`), the `ShadowDagEvaluator` replaying minimal `OpNode` subgraphs over `OverlayPayloadProvider`, `std::visit` consumers (explicitly surfacing capability limits such as `estimateBias(IntervalTensor) -> std::nullopt`), tidy CSV export, and `Diagnostics::register_diagnostics_commands()` wired into `DataManagerPipelineRunner`.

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
   * **Future 3D `TensorData` infrastructure note:** `TensorData::createFromArmadillo(arma::fcube, axes)` currently assigns `RowDescriptor::ordinal(K_slices)` because `RowDescriptor` is tied to axis 0. In Level 1, `nominal` (`TensorData` or `AnalogTimeSeries`) retains the original `RowDescriptor` + `TimeFrame` with `0` Tier-1 changes; future 3D helpers (axis-indexed `RowDescriptor` or 3D NPY/CSV/Parquet savers) can be added cleanly as needed.
2. **Honest Strategy–Capability Matching via `std::variant` + `std::visit`:**
   * Rather than stuffing every possible metric into one struct or defining a closed `QCCode` enum of mutually exclusive gotchas, each propagation strategy produces the exact variant alternative matching what it can mathematically support.
   * Consumers visit `PropagatedUncertainty` and return `std::optional` where a cheap strategy is insufficient (e.g., `estimateBias(IntervalTensor)` returns `std::nullopt`, honestly signaling that endpoint propagation cannot estimate nonlinear bias).
3. **External Tier-2 Ownership (`0 B` on Tier-1 `DataObject`s):**
   * `UncertaintyStore` in Tier-2 `Diagnostics` maps `(VersionedEntityId target, std::string source_label)` → `PropagatedUncertainty` (e.g., `"input_measurement"`, `"pipeline_parameters"`, `"iaaft_null"`). It survives `RenameData`, works on detached previews, auto-invalidates on `edit_version` increments, and leaves Tier-1 `TensorData` / `AnalogTimeSeries` completely unaware of uncertainty.
4. **Reproducible Case-Study Pages (`uv` + Python Plotting, R for Formal Stats):**
   * Each level delivers worked pages under `docs/learning-resources/uncertainty/` where transparent Python (`uv`) data generators feed CSVs into `DataManagerPipelineRunner`, and `matplotlib` renders Before-vs-After figures frozen via Quarto `execute: freeze: auto` (keeping [.github/workflows/docs.yml](../../../.github/workflows/docs.yml) fast with zero C++/Python/R builds in docs CI). Formal Bayesian/GLMM inference stays in R (`brms`, `mgcv`, `glmmTMB`, `ashr`).

```mermaid
flowchart LR
    subgraph S["1. Propagation Strategy (Same ProvenanceDag Replay)"]
        S1["IntervalEndpointStrategy\n(2-3 passes — cheap graph)"]
        S2["UnscentedSigmaPointStrategy\n(2d+1 passes — Level 3)"]
        S3["MonteCarlo / Sobol / Surrogate\n(K passes — full distribution)"]
    end

    subgraph V["2. PropagatedUncertainty (std::variant, 3D TensorData [K, N, C])"]
        V1["IntervalTensor\n[3, N, C]: nom, lo, hi"]
        V2["SigmaPointTensor\n[2d+1, N, C] + weights"]
        V3["EnsembleTensor\n[K, N, C] + nominal"]
    end

    subgraph C["3. std::visit Consumers (Honest Capabilities)"]
        C1["extractBounds() -> All 3\nextractStandardError() -> All 3\nestimateBias() -> nullopt on Interval;\n  2nd-order on SigmaPoint;\n  mean(draws)-nominal on Ensemble\nexportCSV / exportR()"]
    end

    S1 --> V1
    S2 --> V2
    S3 --> V3
    V1 --> C1
    V2 --> C1
    V3 --> C1
```

---

## 2. 5-Level Cumulative Syllabus & Case-Study Map

Each level adds **one** capability to the propagation/consumer stack, and each documentation page isolates a scenario where that error mode is **dominant**:

| Level | Strategy / Representation / Consumer Capability Added | Dominant Error Mode(s) Illustrated | Target Case-Study Page (`docs/learning-resources/uncertainty/`) |
| :---: | :--- | :--- | :--- |
| **1** *(Active)* | **Two core strategies on `ShadowDagEvaluator`:** `IntervalEndpointStrategy` (`IntervalTensor`) + `MonteCarloStrategy` (`EnsembleTensor` via PRNG & live `SobolSequence`); `std::visit` consumers (`extractBounds`, `extractStandardError`, `estimateBias`) | Step-1 measurement noise lost in Step 2; cheap `IntervalTensor` vs. `EnsembleTensor` on nonlinear steps & joint $\pm 10\%$ Sobol cliffs (Gotcha 9) | `cross_step_measurement_propagation.qmd`<br>`pipeline_parameter_sensitivity.qmd` |
| **2** | **Within-observation autocorrelation:** $\tau_{\mathrm{ACF}}$ / $N_{\mathrm{eff}}$ & uncropped signal dispersion estimator + `CouplingStencil` DOF scaling + IAAFT upstream surrogate strategy producing a null `EnsembleTensor` | Slow-indicator baseline SD collapse (Gotcha 7); terminal row shuffling destroying ACF & overlap (Gotcha 2) | [`photometry_baseline_collapse.qmd`](../../learning-resources/uncertainty/photometry_baseline_collapse.qmd)<br>`upstream_surrogate_nulls.qmd` |
| **3** | **End-to-end bias strategies:** `UnscentedSigmaPointStrategy` (`SigmaPointTensor`), SIMEX multi-scale extrapolation, bootstrap/jackknife bias on `EnsembleTensor`, and double-smoothing / split-at-$t=0$ counterfactuals | Kernel over-smoothing & acausal $t = 0$ bleed (Gotcha 6); nonlinear propagation shift (`arccos` near $0^\circ$) where `IntervalTensor` fails | [`psth_oversmoothing_bleed.qmd`](../../learning-resources/uncertainty/psth_oversmoothing_bleed.qmd)<br>`nonlinear_propagation_bias.qmd` |
| **4** | **Typed generative source models (`UncertaintyRegistry`):** root noise specifications feeding straight into Level 1–3 strategies (Poisson counts & spike-sorting FP/FN/jitter; interval onset/offset timing jitter; **composite ML-classifier intervals combining timing jitter + FP/FN**) | Small-bin shot noise (Gotcha 5 `< LLOQ`); noisy trigger/boundary splaying vs. smoothing; ML-classifier state-boundary leakage (Gotcha 1) | `shot_noise_small_bins.qmd`<br>`timing_jitter_and_classifier_noise.qmd`<br>`state_boundary_leakage.qmd` |
| **5** | **Hierarchical & population consumers + GUI:** trial/condition variance decomposition (`Entity Phase 6` `PerTrialRateCheckpoint`), `< 5 ms` Empirical Bayes deconvolution over `{nominal_i, sd_i}`, R `brms`/`ashr` export, & `CorePlotting` ribbon mapper | Double averaging & shape overfit (Gotcha 3); condition stereotypy (Gotcha 4); `p < 0.05` population counting (Gotcha 8) | `double_averaging_overfit.qmd`<br>`condition_stereotypy_confounding.qmd`<br>`population_mixture_deconvolution.qmd` |

---

## 3. Cumulative Implementation Plan (`Levels 1–5`)

### Level 1 (`🟢 Active First Working Draft — Zero Cross-PR Conflict`): `PropagatedUncertainty` Variant, `ShadowDagEvaluator`, Two Strategies (`Interval` + `Ensemble`), & `std::visit` Consumers

#### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`DiagnosticsContracts` (`Tier 2` Interface — `src/Diagnostics/Contracts/`):** Owns the lean `PropagatedUncertainty` variant (`IntervalTensor`, `SigmaPointTensor`, `EnsembleTensor`) backed directly by `std::shared_ptr<TensorData>`, plus `UncertaintySummary` (`nominal`, `lower`, `upper`, `sd`, optional `bias` — pure view struct returned by consumers for plotting/CSV) and lightweight `DiagnosticNote` (open non-exclusive `tag` string, never a closed `QCCode` enum). Depends only on `TensorData` + `Entity` + STL (`0` `<rfl/json.hpp>`, `0` `DataManager`, `0` `TransformsV2`).
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/`):**
    * `Uncertainty/UncertaintyStore.{hpp,cpp}`: External sidecar keyed by `(VersionedEntityId target, std::string source_label)` → `PropagatedUncertainty`.
    * `ShadowDag/ShadowDagEvaluator.{hpp,cpp}`: Compiles minimal $M$-node ancestor `OpNode` subgraphs via `EntityRegistry::findProducerOp`, replays $K$ unbound inputs across thread-local `OverlayPayloadProvider`s via `Transforms::V2::executePipeline` (`0` `DataManager` clones, `0` `EntityRegistry` locks/slots, bitwise deterministic across threads), and packs outputs lock-free into `arma::fcube(N_rows, C_features, K_slices)` → 3D `TensorData`. Ships **two strategies in Level 1**:
      1. `IntervalEndpointStrategy` → produces `IntervalTensor` (`[3, N_rows, C_features]`: `nominal`, `lower`, `upper`).
      2. `MonteCarloStrategy` (PRNG input perturbation + already-live `SobolSequence` / `ParameterPerturbation` / `TransformSensitivityRegistry` parameter perturbation) → produces `EnsembleTensor` (`[K_draws, N_rows, C_features]`).
    * `Consumers/UncertaintyConsumers.{hpp,cpp}`: `std::visit` consumers (`extractBounds`, `extractStandardError`, `estimateBias` [returning `std::nullopt` for `IntervalTensor`], `compareNominalVsPropagated`).
    * `Export/PropagatedUncertaintyCSVExport.{hpp,cpp}`: Serializes summary bounds/SE/bias or full $K$-draw slices into tidy CSV with `#` metadata headers for Python (`uv` + `matplotlib`) and R (`readr` / `brms`).
    * `register_diagnostics_commands.{hpp,cpp}`: Registers headless `ICommand`s (`PropagateInputUncertainty`, `PropagateParameterSensitivity`) invoked from `DataManagerPipelineRunner/main.cpp`.
* **Non-Goals / Forbidden Knowledge:**
  * **`src/Commands/`, `src/Entity/`, `src/DataObjects/`, `src/DataManager/`, and `src/WhiskerToolbox/` are 100% untouched** (`0` merge conflicts with Entity `5.4`, `ShadowOracle S4`, or Widget Command Routing).
  * `TransformsV2` kernels remain 100% pure deterministic single-draw functions.
  * No closed `QCCode` enum, no gotcha-named struct fields, and no `"LegacyWrongMode"` switches in production C++.

#### 2. Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `DiagnosticsContracts` | `Tier 2` (Interface) | **NEW:** `Diagnostics/Contracts/PropagatedUncertainty.hpp` (`TensorData.hpp` + `Entity/EntityTypes.hpp` + STL only) | `INTERFACE WhiskerToolbox::TensorData WhiskerToolbox::Entity` | Leaf header-only target |
| `Diagnostics` | `Tier 2` | **NEW:** `Uncertainty/UncertaintyStore.hpp`, `ShadowDag/ShadowDagEvaluator.hpp`, `Consumers/UncertaintyConsumers.hpp`, `Export/PropagatedUncertaintyCSVExport.hpp`, `register_diagnostics_commands.hpp` | `PUBLIC DiagnosticsContracts`, `PUBLIC DataManager`, `PUBLIC TransformsV2`, `PRIVATE Commands`, `PRIVATE spdlog::spdlog` | `Diagnostics` + `DataManagerPipelineRunner` + `test_diagnostics` |
| `DataManagerPipelineRunner` | `Tier 2` (CLI) | `None` (`main.cpp` calls `register_diagnostics_commands()`) | `PRIVATE WhiskerToolbox::Diagnostics` | Single CLI executable |
| `test_diagnostics` | `Test` | **NEW:** `tests/Diagnostics/PropagatedUncertainty.test.cpp`, `tests/Diagnostics/ShadowDagEvaluator.test.cpp` | `PRIVATE DataManager`, `PRIVATE TransformsV2` (`--whole-archive`), `PRIVATE Commands` | Single leaf test binary |

#### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google)

```cpp
// NEW: src/Diagnostics/Contracts/PropagatedUncertainty.hpp
// Lean TensorData-backed uncertainty representations matched to propagation strategy.
// 3D Armadillo cube layout: TensorData shape [K_slices, N_rows, C_features], where each
// cube.slice(k) is one contiguous [N_rows, C_features] draw/endpoint matrix.
namespace Neuralyzer::Diagnostics {

/// Cheap 2-3 pass endpoint/interval propagation (shape: [3, N_rows, C_features]: nominal, lower, upper).
/// Suitable for fast monotonic/linear interactive plotting; CANNOT estimate nonlinear bias.
struct IntervalTensor {
    std::shared_ptr<TensorData const> bounds;  ///< Shape [3, N_rows, C_features] (slices: 0=nominal, 1=lower, 2=upper)
    std::shared_ptr<TensorData const> nominal; ///< 2D [N_rows, C_features] carrying RowDescriptor & TimeFrame
    double nominal_confidence_level = 0.95;    ///< Intended coverage (exact only for monotonic/linear transforms)
};

/// Level 3: Deterministic 2d+1 weighted Unscented Transform propagation (shape: [2d+1, N_rows, C_features]).
/// Captures both covariance and 2nd-order nonlinear bias at low pass count.
struct SigmaPointTensor {
    std::shared_ptr<TensorData const> points;  ///< Shape [2d+1, N_rows, C_features]
    std::shared_ptr<TensorData const> nominal; ///< 2D [N_rows, C_features] carrying RowDescriptor & TimeFrame
    std::vector<double> mean_weights;          ///< Length == 2d + 1
    std::vector<double> cov_weights;           ///< Length == 2d + 1
};

/// Full empirical pushforward / sampling distribution (shape: [K_draws, N_rows, C_features]).
/// Captures arbitrary skew, nonlinear bias (mean(draws) - nominal), cliffs, and direct R export.
struct EnsembleTensor {
    std::shared_ptr<TensorData const> draws;   ///< Shape [K_draws, N_rows, C_features] (axis 0 = "draw")
    std::shared_ptr<TensorData const> nominal; ///< 2D [N_rows, C_features] carrying RowDescriptor & TimeFrame
    std::size_t n_degenerate_draws = 0;        ///< Draws dropped due to empty/degenerate upstream output
};

using PropagatedUncertainty = std::variant<
        IntervalTensor,
        SigmaPointTensor,
        EnsembleTensor>;

/// Lightweight 2D TensorData views returned by std::visit consumers (shape [N_rows, C_features]).
struct ExtractedBounds {
    std::shared_ptr<TensorData> lower;
    std::shared_ptr<TensorData> upper;
    double confidence_level = 0.95;
};

/// Thin, open, non-exclusive annotation derived by consumers (never a closed enum).
struct DiagnosticNote {
    std::string tag;        ///< Open dot-delimited identifier (e.g. "bias.exceeds_sd", "interval.bias_unavailable")
    double metric_value = 0.0;
    std::string summary;
};

} // namespace Neuralyzer::Diagnostics
```

```cpp
// NEW: src/Diagnostics/Consumers/UncertaintyConsumers.hpp
namespace Neuralyzer::Diagnostics {

/// Extract [lower, upper] 2D TensorData bounds at @p confidence_level across all variant alternatives.
[[nodiscard]] std::optional<ExtractedBounds> extractBounds(
        PropagatedUncertainty const & uncertainty,
        double confidence_level = 0.95);

/// Extract per-cell standard error 2D TensorData ([N_rows, C_features]) across all variant alternatives.
[[nodiscard]] std::optional<std::shared_ptr<TensorData>> extractStandardError(
        PropagatedUncertainty const & uncertainty);

/// Estimate per-cell nonlinear/empirical bias 2D TensorData ([N_rows, C_features]).
/// Returns std::nullopt for IntervalTensor (honest capability limit);
/// returns weighted mean - nominal for SigmaPointTensor;
/// returns empirical draw mean - nominal for EnsembleTensor.
[[nodiscard]] std::optional<std::shared_ptr<TensorData>> estimateBias(
        PropagatedUncertainty const & uncertainty);

/// Extract combined Total RMSE = sqrt(sd^2 + bias^2) (equals sd when bias is unavailable/zero).
[[nodiscard]] std::optional<std::shared_ptr<TensorData>> extractTotalRMSE(
        PropagatedUncertainty const & uncertainty);

} // namespace Neuralyzer::Diagnostics
```

```cpp
// NEW: src/Diagnostics/ShadowDag/ShadowDagEvaluator.hpp
namespace Neuralyzer::Diagnostics {

/// Maps a terminal draw DataTypeVariant into a 2D [N_rows, C_features] TensorData (handles
/// AnalogTimeSeries, 2D TensorData, or variable-cardinality scalar estimands uniformly).
using DrawToTensorFn = std::function<std::optional<std::shared_ptr<TensorData>>(
        DataTypeVariant const & draw_output)>;

/// Strategy 1 (Level 1): Cheap 2-3 pass endpoint generator (low_input, high_input) per root.
struct IntervalEndpointStrategy {
    double confidence_level = 0.95;
    /// Given (root_id, base_payload, sign in {-1, +1}), returns perturbed endpoint DataTypeVariant.
    std::function<std::optional<DataTypeVariant>(
            EntityId root_container_id,
            DataTypeVariant const & base_payload,
            int endpoint_sign)> perturb_endpoint;
};

/// Strategy 2 (Level 1): K-draw Monte Carlo / Sobol input perturbation generator.
struct MonteCarloInputStrategy {
    std::size_t num_draws = 64;
    std::uint64_t master_seed = 0x5EED1234ULL;
    std::size_t max_worker_threads = 0; ///< 0 = hardware concurrency
    std::stop_token stop_token{};
    std::function<std::optional<DataTypeVariant>(
            EntityId root_container_id,
            DataTypeVariant const & base_payload,
            std::uint64_t draw_seed)> perturb_draw;
};

/// Strategy 3 (Level 1, Gotcha 9): K-draw Sobol parameter sweep via TransformSensitivityRegistry.
struct SobolParameterStrategy {
    TransformSensitivityRegistry const * sensitivity_reg = nullptr;
    SobolPerturbationOptions sobol_opts{};
    std::size_t max_worker_threads = 0;
    std::stop_token stop_token{};
};

class ShadowDagEvaluator {
public:
    ShadowDagEvaluator(
            IPayloadProvider const & base_payloads,
            EntityRegistry const & registry);

    /// Replay compiled ancestor OpNode subgraph using IntervalEndpointStrategy -> IntervalTensor.
    [[nodiscard]] std::optional<IntervalTensor> propagate(
            VersionedEntityId target,
            IntervalEndpointStrategy const & strategy,
            DrawToTensorFn const & to_tensor) const;

    /// Replay compiled ancestor OpNode subgraph using MonteCarloInputStrategy -> EnsembleTensor.
    [[nodiscard]] std::optional<EnsembleTensor> propagate(
            VersionedEntityId target,
            MonteCarloInputStrategy const & strategy,
            DrawToTensorFn const & to_tensor) const;

    /// Replay compiled ancestor OpNode subgraph using SobolParameterStrategy -> EnsembleTensor.
    [[nodiscard]] std::optional<EnsembleTensor> propagate(
            VersionedEntityId target,
            SobolParameterStrategy const & strategy,
            DrawToTensorFn const & to_tensor) const;
};

} // namespace Neuralyzer::Diagnostics
```

```cpp
// NEW: src/Diagnostics/Uncertainty/UncertaintyStore.hpp
namespace Neuralyzer::Diagnostics {

/// External Tier-2 sidecar keyed by (VersionedEntityId target, source_label) -> PropagatedUncertainty.
/// Survives RenameData, supports detached previews, auto-invalidates on version mismatch.
class UncertaintyStore {
public:
    void put(VersionedEntityId target, std::string source_label, PropagatedUncertainty value);
    [[nodiscard]] std::optional<PropagatedUncertainty> find(
            VersionedEntityId target,
            std::string_view source_label) const;
    [[nodiscard]] std::vector<std::pair<std::string, PropagatedUncertainty>> findAllForTarget(
            VersionedEntityId target) const;
    void eraseContainer(EntityId container_id);
};

} // namespace Neuralyzer::Diagnostics

// NEW: src/Diagnostics/register_diagnostics_commands.hpp
namespace Neuralyzer::Diagnostics {
/// Register headless Diagnostics commands (`PropagateInputUncertainty`, `PropagateParameterSensitivity`)
/// with CommandRegistry. Called by DataManagerPipelineRunner/main.cpp (safe to call multiple times).
void register_diagnostics_commands();
} // namespace Neuralyzer::Diagnostics
```

#### 4. Alternatives Considered & Sub-Steps (`Steps 1.1–1.4`)
* **Alternatives Considered:**
  * *Selected:* Strategy-matched `std::variant<IntervalTensor, SigmaPointTensor, EnsembleTensor>` backed directly by 3D `TensorData` (`arma::fcube` `[K_slices, N_rows, C_features]`) stored externally in `UncertaintyStore`, with `std::visit` consumers and Level 1 shipping both `IntervalEndpointStrategy` and `MonteCarloStrategy` / `SobolParameterStrategy`.
  * *Rejected:* (a) Custom parallel-vector container (`UncertaintyBudget` / `EvaluatedCurve`) duplicating `TensorData` axes, storage, and Armadillo math; (b) closed `QCCode` enum of mutually exclusive gotchas; (c) embedding uncertainty columns inside Tier-1 `TensorData`'s primary matrix (pollutes `MLCore` PCA/clustering); (d) forcing every consumer to run $K = 256$ Monte Carlo draws even for cheap interactive graphs.
* **Step 1.1 (`DiagnosticsContracts` + `UncertaintyConsumers` + `UncertaintyStore`):** Implement `PropagatedUncertainty.hpp`, `UncertaintyConsumers.{hpp,cpp}` (Armadillo `arma::mean(cube, 2)` / `arma::stddev(cube, 0, 2)` / quantiles + `std::nullopt` bias on `IntervalTensor`), `UncertaintyStore.{hpp,cpp}`, and Catch2 unit tests.
* **Step 1.2 (`ShadowDagEvaluator` Core + Both Level-1 Strategies):** Implement minimal ancestor `OpNode` subgraph compilation via `EntityRegistry::findProducerOp` + thread-local `OverlayPayloadProvider` replay via `Transforms::V2::executePipeline` (asserting `0` `EntityRegistry` slot allocations, `RenameData` invariance, and bitwise multi-thread determinism), implementing both `IntervalEndpointStrategy` (`IntervalTensor`) and `MonteCarloInputStrategy` + `SobolParameterStrategy` (`EnsembleTensor`).
* **Step 1.3 (CSV Export + `DataManagerPipelineRunner` Commands):** Implement `PropagatedUncertaintyCSVExport` (both summary bounds/SE/bias CSV and full $K$-draw CSV for R/Python) and register `PropagateInputUncertainty` + `PropagateParameterSensitivity` via `register_diagnostics_commands()` in `DataManagerPipelineRunner/main.cpp`.
* **Step 1.4 (First Two Level-1 Quarto Case-Study Pages):** Author `cross_step_measurement_propagation.qmd` (explicitly contrasting `IntervalTensor` vs. `EnsembleTensor` on a linear vs. nonlinear multi-step pipeline!) and `pipeline_parameter_sensitivity.qmd` (Gotcha 9 Sobol sweep), rendered via `uv` + Python `matplotlib` and frozen with Quarto `freeze: auto`.

---

### Level 2: Within-Observation Autocorrelation ("Uncertainty Coming From Inside the House")

* **Core Capability Added:**
  * Lightweight autocorrelation / effective-sample analyzer (`tau_acf`, `n_effective`, uncropped `signal_dispersion` strictly distinct from mean SEM) + `CouplingStencil::noise_variance_gain` propagation across `OpNode` edges.
  * **Upstream Surrogate Strategy** (IAAFT phase randomization for `AnalogTimeSeries`, bout-preserving permutation for interval-gated traces) running through Level 1's `ShadowDagEvaluator` to produce a null **`EnsembleTensor`** stored under source label `"iaaft_null"` / `"bout_null"`.
* **Dominant-Mode Case Studies:**
  * [`photometry_baseline_collapse.qmd`](../../learning-resources/uncertainty/photometry_baseline_collapse.qmd) *(Gotcha 7: slow GCaMP $\tau \approx 1\text{ s}$ autocorrelation + uncropped signal dispersion vs. mean SEM—contrasting a naive Python script against Neuralyzer without adding `"LegacyWrongMode"` to C++)*.
  * `upstream_surrogate_nulls.qmd` *(Gotcha 2: comparing terminal row shuffle against an upstream IAAFT `EnsembleTensor`)*.

---

### Level 3: End-to-End Bias Strategies (`SigmaPointTensor`, SIMEX, Double-Smoothing, & Counterfactuals)

* **Core Capability Added:**
  * **`UnscentedSigmaPointStrategy` → `SigmaPointTensor`** ($2d + 1$ deterministic weighted DAG passes recovering both covariance and 2nd-order nonlinear bias cheaply).
  * **SIMEX multi-scale extrapolation** (running `ShadowDagEvaluator` at noise scales $\lambda \in \{0, 0.5, 1, 2\}$ and extrapolating to $\lambda = -1$ for MLE measurement-error bias estimation).
  * **Operator smoothing bias & boundary counterfactuals:** Double-smoothing ($K_h * \hat{f}_h - \hat{f}_h$), leave-one-trial-out CV bandwidth $h_{\mathrm{CV}}^*$, and symmetric vs. split-at-$t=0$ counterfactual comparison.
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
    double ar1_rho = 0.0;
    std::shared_ptr<std::vector<float> const> per_element_likelihood{};
};
struct PointProcessErrorModel {
    double false_positive_prob = 0.0;
    double false_negative_rate_hz = 0.0;
    ClockTicks timing_jitter_sd_ticks{0};
};
struct AnalogNoiseModel { double noise_sd = 0.0; double ar1_rho = 0.0; };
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

* **Co-Implemented With:** [`Entity Phase 6`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-summary-contract--per-trial-checkpoint-leases--wave-1-parallel-start--wave-23-glue) (`AxisScale`, `RowType::ContainerCohort`, `SufficiencyBundlePreset`, Tier-2 Qt-free `EventRateEstimation` extraction with `PerTrialRateCheckpoint` & `std::throw_with_nested` removal, and `OpInputKind` / `mapping_input_slot` emission).
* **Core Capabilities Added:**
  * **Hierarchical trial & condition decomposition:** Compare single-trial variance vs. collapsed-mean variance via leased `PerTrialRateCheckpoint` (Gotcha 3), and condition-mean vs. within-condition residual variance via `OpInputKind::ConditionFactor` + `TensorDesign` `SubtractConditionMean` preset + trial-swap `EnsembleTensor` (Gotcha 4).
  * **Population Empirical Bayes consumer (`src/Diagnostics/Population/EmpiricalBayesMixture.hpp`):** `< 5 ms` Armadillo EM operating directly on `{nominal, extractStandardError(u)}` across a `ContainerCohort` (Gotcha 8: noise-corrected responder prevalence, empirical null baseline $(\hat{\mu}_0, \hat{\tau}_0)$, and 2D conjunctive enrichment).
  * **Lossless R Handoff (`Export/RStarterGenerator.hpp` & `PlotDataExport`):** Links only `DiagnosticsContracts`; exports `(spike_count, exposure_sec)`, `<col>_meas_sd` from `extractStandardError`, full `EnsembleTensor::draws` for `brms::brm_multiple()`, and `ashr` `.R` starters.
  * **Ambient GUI (`CorePlotting` & `WhiskerToolbox`):**
    * `CorePlotting/Mappers/ConfidenceBandMapper.hpp` links **only `DiagnosticsContracts`**, mapping `ExtractedBounds` + optional `estimateBias` halo + null `EnsembleTensor` reference band into OpenGL & `PlottingSVG` batches.
    * `WhiskerToolbox/Plots/Common/DiagnosticPillWidget.hpp` renders non-exclusive `DiagnosticNote` summaries with zero statistical math in Qt widget `.cpp` files.
* **Dominant-Mode Case Studies:**
  * `double_averaging_overfit.qmd` *(Gotcha 3)*, `condition_stereotypy_confounding.qmd` *(Gotcha 4)*, and `population_mixture_deconvolution.qmd` *(Gotcha 8)*.

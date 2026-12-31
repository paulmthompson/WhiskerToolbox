# 3-Keypoint Angle Uncertainty Pilot — Level-1 Status & Remaining Gate

> **Status:** **Phases 1–3 Complete (Gates 0–5b ✅ Passed).** Remaining work: **Phase 4 (`Gate 6`)** — Before-vs-After figure rendering and graduation into `docs/learning-resources/uncertainty/cross_step_measurement_propagation.qmd`.  
> **Parent Roadmap:** [Propagated Uncertainty & Diagnostics — 5-Level Strategy/Variant Roadmap](uncertainty_and_diagnostics_roadmap.md).

---

## 1. Completed Vertical Slice (`Phases 1–3` — Shipped & Verified)

All C++23 infrastructure for Level-1 input-perturbation propagation—from loading three separate `PointData` CSVs through multi-input `TensorDesign`, unary `TransformsV2`, detached shadow-DAG replay with both strategies (`IntervalTensor` and `EnsembleTensor`), and 2D/3D `.csv`/`.npy`/`.parquet` export—is implemented, `arch-reviewer`/`clang-tidy` clean, and verified via Catch2 + the untracked ad-hoc `DataManagerPipelineRunner` timing harness.

| Gate | Shipped Components & Key Files | Verified Receipt (`my-clang-release`, ASan, single-threaded) |
| :---: | :--- | :--- |
| **Gate 0–1** | 3D/N-D `.npy` (`src/IO/formats/Numpy/tensordata/`), 3D CSV rank guard + opt-in tidy long-form (`src/IO/formats/CSV/tensors/`), 2D/3D Apache Parquet saver & `std::expected` loader (`src/IO/formats/Parquet/tensors/`) | `[64, 50000, 1]` (3.2M floats) round-trips bit-exact: `.npy` ~69 ms net, Snappy `.parquet` `8.55 MB` (~60 ms write / ~115 ms reload) |
| **Gate 2–3** | `CoreGeometry::angle_between_three_points` (`src/CoreGeometry/`), `BuildTensorDesign` command (`src/TensorDesign/Commands/`), unary `TensorThreePointAngle` (`TensorData -> AnalogTimeSeries`, `src/TransformsV2/algorithms/TensorThreePointAngle/`) + `RunTransformsV2Pipeline` `"TensorData"` support | `max_angle_err_deg <= 8.1e-6 deg` across all `50,000` frames; ~26 ms incremental compute + CSV export over Gate 2 |
| **Gate 4** | Tier-2 `DiagnosticsContracts` (`STATIC`, forward-declaring `TensorData`, `PropagatedUncertainty = std::variant<EnsembleTensor, IntervalTensor>`), `UncertaintyStore` *(Gate 4 stepping stone; retired in `Step 1.6` once `"PropagateUncertainty"` `OpNode` + `EntityRegistry::findConsumerOps` lands)*, `UncertaintyConsumers`, and clean 3-way shadow replay split:<br>1. `ShadowDag/CompiledShadowDag.{hpp,cpp}` (PIMPL, strategy-/noise-agnostic `evaluateOnce(OverlayPayloadProvider&)`)<br>2. `Perturbations/{Gaussian,CoordinateShift}Perturbation.{hpp,cpp}`<br>3. `Propagation/{MonteCarlo,DeltaInterval}Propagator.{hpp,cpp}` | `test_diagnostics_all` green: **`0` `EntityRegistry` slot/`OpNode` allocations**, bitwise seed determinism, `RenameData` invariance, analytical SD ($\approx 5.73^\circ$) at $90^\circ$, opposite-sign Jensen bias at $2^\circ$/$178^\circ$ |
| **Gate 5a–5b** | `PropagateUncertainty` command (`strategy: "ensemble" \| "interval"`, `src/Diagnostics/Commands/`), `register_diagnostics_commands()` wired into `DataManagerPipelineRunner/main.cpp`, generic `output_*_key` static validation in `JsonPipelineValidator.cpp` | **`N = 50,000` side-by-side (ASan):**<br>• `interval` (12 passes): **`265.5 ms`** (`2.23 ms` at $N=200$), **`10.48×` faster** than `ensemble` `K=64`<br>• `ensemble` (`K=64`): **`2783.4 ms`** (`15.5 ms` at $N=200$), `K=16 → K=64` scaling = **`3.64×`** ($\le 4.5\times$ guardrail), `745 MB` peak RSS<br>• **Boundary contrast at $2^\circ$:** `interval.lower = -6.15°` (linearized spillover, 4 cols, `estimateBias() == nullopt`) vs. `ensemble.lower = +0.28°` (bounded, 5 cols, `bias = +1.54°`) |

### Architectural Invariants Locked In
* **Zero Tier-0/Tier-1 uncertainty leakage & `DataObject`-first session persistence:** `DiagnosticsContracts` forward-declares `TensorData` (`PRIVATE WhiskerToolbox::TensorData`); Tier-1 objects pay `0 B` overhead; persistent session outputs are standard 2D/3D `TensorData` containers in `DataManager` linked via `"PropagateUncertainty"` `OpNode`s in `EntityRegistry` (retiring the Gate-4 `UncertaintyStore` sidecar in `Step 1.6`); `CompiledShadowDag` stays completely independent of noise models and propagation strategies (adding `DeltaIntervalPropagator` required **zero** edits to `CompiledShadowDag`).
* **Consistent timing & allocation guardrails:** Keep isolating `DataManagerPipelineRunner --version` startup baseline (~`380 ms` LibTorch `dlopen` floor) from in-process `PropagateUncertainty` logs, checking `0` `EntityRegistry` slot allocations and linear $K$ scaling whenever new strategies or perturbations are added.

---

## 2. Remaining Work — Phase 4 (`🟢 Gate 6`: Figure Validation & Quarto Graduation)

* [x] **Step 4.1 — Render 3-Panel Before-vs-After Figure (Untracked Ad-Hoc Pilot):**
  * Rendered via Python (`numpy` + `pyarrow` + `matplotlib`) directly from the Gate 5b `angle_interval_summary.parquet`, `angle_ensemble_summary.parquet`, and `angle_ensemble_draws.{npy,parquet}` exports (`max_abs_diff = 0.0` bit-exact 3D `.npy` ↔ `.parquet` parity across `3,200,000` float32 values):
    * **Panels A–C (Before vs. After):** Nominal point estimate vs. linearized `IntervalTensor` (visible `<0°` / `>180°` spillover: `1,729` `<0°`, `3,360` `>180°` at $N=50{,}000$) vs. `EnsembleTensor` (`0` OOB frames + 3D draw spaghetti).
    * **Panels D–E ($N=50{,}000$ quantitative validation):** Both strategies match analytical $\sigma(\theta) = \frac{\sigma_{\mathrm{px}}}{L}\sqrt{4 - 2\cos\theta}$ across the interior ($4.05^\circ \to 5.73^\circ \to 7.02^\circ$), while only `EnsembleTensor` captures boundary SD compression and recovers the nonlinear folding bias (`+0.65°` near $0^\circ$, `-1.79°` near $180^\circ$) blind to ground truth. *(Note: `Rscript` is not installed in this WSL distro; Python `pyarrow` + `numpy` verified both 2D and 3D Parquet schemas.)*
* [ ] **Step 4.2 — Graduate to Version-Controlled Docs & Regression Test:**
  * Author `docs/learning-resources/uncertainty/cross_step_measurement_propagation.qmd` (rendered locally with Quarto `execute: freeze: auto`) and register it in `docs/_quarto.yml` and `docs/learning-resources/index.qmd`.
  * Add a lightweight end-to-end Catch2 / CLI regression test locking the finalized `pilot_pipeline.json` workflow (`--validate` + execution).

> **Post-Pilot Level-1 Hardening (`Steps 1.6–1.7`):** Follow-up guardrails generalizing Level 1 beyond pointwise 3-keypoint geometry—composed `CouplingStencil` validation on `DeltaIntervalPropagator`, shared Step-1 offset noise (`shared_offset_sd` for Concepts 3–4), `"PropagateUncertainty"` `OpNode` emission onto materialized 2D/3D `TensorData` in `DataManager`, `SobolParameterPropagator` (`[K, D_knobs]` Tornado attribution & `TransformsV2::SummarizeTensorEstimand`), and `ShadowOracle` metamorphic uncertainty laws (`Laws U1–U4`, shipped in [`EntityInvariantChecker.qmd`](../DataManager/Entity/EntityInvariantChecker.qmd))—are specified in [uncertainty_and_diagnostics_roadmap.md](uncertainty_and_diagnostics_roadmap.md#3-cumulative-implementation-plan-levels-15).

# 3-Keypoint Angle Uncertainty Pilot — Step-by-Step Level-1 Roadmap

> **Status:** Active concrete vertical pilot for **Level 1** of [Propagated Uncertainty & Diagnostics — 5-Level Strategy/Variant Roadmap](uncertainty_and_diagnostics_roadmap.md).  
> **End-to-End Target:** Load **3 separate `PointData` CSVs** (`kp1`, `kp2`, `kp3`) → assemble a 6-column `TensorData` via **`TensorDesign` (Path A)** → compute the **3-point vertex angle** via a unary `TransformsV2` step → propagate isotropic keypoint noise ($\sigma_{\mathrm{px}}$) through the `ProvenanceDag` using **both Level-1 strategies** (`IntervalTensor` vs. `EnsembleTensor`) → export 2D summaries and 3D `[K, N, C]` draw tensors via **`.npy`**, **`.csv`**, and **`.parquet`** → plot Before-vs-After figures in Python (`uv` + `matplotlib`).  
> **Validation Protocol:** Maintain an **untracked local ad-hoc validation script** (never staged or committed to git) that generates synthetic 3-keypoint CSVs, invokes `DataManagerPipelineRunner` on a pilot JSON, and tracks which milestone gate (`Gate 0` → `Gate 6`) passes after each small PR.

---

## 1. Architecture Overview & Ad-Hoc Validation Gates

### Why This Concrete Pilot?
Computing the angle $\theta_t = \angle(\mathbf{p}_{1,t}, \mathbf{p}_{2,t}, \mathbf{p}_{3,t})$ from three separately tracked `PointData` streams exercises every real boundary of Level 1 in one compact problem:
1. **Multi-input `ProvenanceDag` (`TensorDesign` `OpNode` + unary `TransformsV2` `OpNode`)** — without blocking on ternary `FlatZipView` extensions in `TransformsV2`.
2. **Real nonlinear geometry** — when the joint passes near $0^\circ$ or $180^\circ$ (or short lever arms), `IntervalTensor` (cheap 3-pass endpoint bounds) visibly diverges from `EnsembleTensor` ($K$-draw distribution), directly proving why the `PropagatedUncertainty` variant exists.
3. **Real 2D & 3D `TensorData` IO** — exercises `.npy`, `.csv`, and `.parquet` export for both 2D summary tables (`[N, 5]`) and 3D draw cubes (`[K, N, C]`).

### Ad-Hoc Local Validation Harness (Untracked — Never Committed)

Keep a local scratch directory outside git tracking (e.g. `local_pilot/` listed in `.git/info/exclude`, or `<scratch>/keypoint_angle_pilot/`):
* `generate_keypoints.py` (`uv run`): synthesizes both a **smoke scale** ($N = 200$ frames, quick visual check) and a **performance scale** ($N = 50{,}000\text{–}200{,}000$ frames, matching real 500 Hz–1 kHz behavioral video sessions) of 3 2D keypoints sweeping a joint angle from $15^\circ \to 165^\circ$ (plus a near-$0^\circ$ segment), writing `kp1.csv`, `kp2.csv`, `kp3.csv`, and `true_angle.csv`.
* `pilot_pipeline.json`: evolves step-by-step as new capabilities land; executed via `DataManagerPipelineRunner --pipeline pilot_pipeline.json --output-dir out`.
* `check_pilot.py` (`uv run`): validates numerical correctness, records consistent timing + peak memory (`ru_maxrss` / `/usr/bin/time -v`) at every gate, and plots naive vs. `IntervalTensor` vs. `EnsembleTensor`.

#### Consistent Timing & Allocation-Footgun Guardrails (Run at Every Gate)

Because `DataManagerPipelineRunner` links `DeepLearning` (LibTorch `.so`) and `PythonRuntime`, **process startup (`dlopen` of `libtorch`) can dominate wall-clock time** compared to actual computation. To avoid stepping on silent Entity/SoA heap-allocation footguns while separating loader overhead from compute:

1. **Subtract / isolate process startup baseline:** On every ad-hoc run, time `DataManagerPipelineRunner --version` once to record `startup_baseline_ms` (LibTorch `.so` load floor) alongside `total_wall_ms`, and log **in-process per-stage timings** (`load_ms`, `tensor_design_ms`, `angle_transform_ms`, `propagate_ms`, `ms_per_draw`, `save_ms`) from the runner / commands so regressions inside compute cannot hide behind startup time.
2. **Track peak RSS & scaling across two sizes ($N = 200$ vs. $N = 100{,}000$) and two draw counts ($K = 16$ vs. $K = 64$):**
   * Log `peak_rss_mb` (via `resource.getrusage(RUSAGE_CHILDREN).ru_maxrss` or `/usr/bin/time -v`) in a local `timings.jsonl` ledger after every step so sudden memory blow-ups stand out immediately.
   * Spot-check with **`heaptrack`** (`HEAPTRACK_EXECUTABLE` is already configured in `CMakeUserPresets.json`) whenever `ms_per_draw` or `peak_rss_mb` jumps unexpectedly—verifying zero accidental per-element heap allocations, zero `DataManager` clones, and zero `std::unordered_map` hash storms in hot loops.
3. **Hard Entity-System Footgun Assertions (Catch2 + Ad-Hoc):**
   * **`0` `EntityRegistry` slot allocations** during all `K` shadow draws (`registry.totalSlotCount()` before == after `ShadowDagEvaluator::propagate`).
   * **Linear scaling in $N$ and $K$:** `propagate_ms(K=64) / propagate_ms(K=16)` stays $\le 4.5\times$ (and $< 4\times$ with multi-threading), and memory scales strictly with `K * N * C * sizeof(float)` + tiny thread-local `OverlayPayloadProvider` scratch rather than $O(K)$ copies of the full workspace.
   * **Non-ASan timing sanity:** Note in the local ledger whether the build preset has `enableAddressSanitizer=TRUE` (e.g., `my-clang-release`), since ASan inflates heap/RSS and loop overhead $2\text{–}4\times$.

| Gate | Unlocked By | Concrete Ad-Hoc Verification |
| :---: | :---: | :--- |
| **Gate 0** | *✅ Passed* | `DataManagerPipelineRunner` loads `kp1.csv`, `kp2.csv`, `kp3.csv` as 3 `PointData` keys (`--validate` passes). |
| **Gate 1** | **Phase 1 (`Steps 1.1–1.3` — *✅ Passed*)** | 3D `[K, N, C]` `TensorData` exports & reloads cleanly without truncation across `.npy` (`[64, 50000, 1]` in ~69 ms), `.csv` (long-form), and `.parquet` (`8.55 MB` Snappy, ~60 ms write / ~115 ms reload under ASan). |
| **Gate 2** | **Step 2.1 (*✅ Passed*)** | `BuildTensorDesign` command builds 6-column `keypoints_table` (`[N, 6]`) from `(kp1, kp2, kp3)` via `derived_from_source` and saves `.parquet`/`.npy` (`24.7 ms` net at $N = 200$; `575 ms` net at $N = 50{,}000$ incl. 150k CSV load + 3D IO under ASan). |
| **Gate 3** | **Step 2.2 (*✅ Passed*)** | `TensorThreePointAngle` computes nominal `joint_angle` (`AnalogTimeSeries`) from `keypoints_table` via `RunTransformsV2Pipeline`, matching analytical angles to $\le 8.1 \times 10^{-6}\text{ deg}$ across all 50,000 frames (~26 ms net compute + CSV export over Gate 2 under ASan). |
| **Gate 4** | **Steps 3.1–3.2 (*✅ Passed*)** | Catch2 tests (`MonteCarloPropagator.test.cpp`) verify `CompiledShadowDag`, `GaussianPerturbation`, and `MonteCarloPropagator` propagate `EnsembleTensor` (`[128, N, 1]` and intermediate `[32, N, 6]`) across the 2-hop `TensorDesign -> TensorThreePointAngle` DAG (`0` `EntityRegistry` slot/`OpNode` allocations, `RenameData` invariance, bitwise seed determinism, positive/negative Jensen bias at $2^\circ$/$178^\circ$, analytical SD at $90^\circ$). |
| **Gate 5a** | **Step 3.3 (*✅ Passed*)** | `PropagateUncertainty` (`strategy: "ensemble"`) in `pilot_pipeline.json` passes `--validate` and emits `angle_ensemble_summary.csv`/`.parquet` (`["nominal", "lower", "upper", "sd", "bias"]`) and 3D `angle_ensemble_draws.npy`/`.parquet` via `saves[]`. Under ASan (single-threaded): `smoke_N200_K64` = `19.0 ms` (`0.30 ms/draw`), `session_N50k_K16` = `762.5 ms` (`47.7 ms/draw`, `640.8 MB` RSS), `session_N50k_K64` = `2727.6 ms` (`42.6 ms/draw`, `756.0 MB` RSS), scaling ratio **`3.58x`** for $4\times$ draws ($\le 4.5\times$ guardrail). |
| **Gate 5b** | **Step 3.4 (*✅ Passed*)** | Extended `PropagatedUncertainty` to `std::variant<EnsembleTensor, IntervalTensor>` with `CoordinateShiftPerturbation` + `DeltaIntervalPropagator` (`CompiledShadowDag` untouched!). Side-by-side ad-hoc pilot (`N=50k`, ASan): `interval` (`12` passes) ran in **`265.5 ms`** (**`10.48×` faster** than `ensemble` `K=64` at `2783.4 ms`), agreed in the linear mid-sweep (`5.78°` vs. `6.28°`), and diverged near $2^\circ$ (`interval.lower = -6.15°` with no bias column vs. `ensemble.lower = +0.28°` with `bias = +1.54°`). |
| **Gate 6** | **Phase 4 (`🟢 Next`)** | `check_pilot.py` renders a clean 3-panel Before-vs-After figure (Nominal vs. linearized `IntervalTensor` vs. `EnsembleTensor`), ready to graduate into Quarto `cross_step_measurement_propagation.qmd`. |

---

## 2. Phase 1 — `TensorData` 2D & 3D Export Foundation (Small IO PRs)

### Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Module & Tier:** **`DataManagerIO` (`Tier 2` — `src/IO/formats/{Numpy,CSV,Parquet}/`)**: Owns serialization/deserialization of `TensorData` (`2D` and `3D`) without leaking format libraries (`npy`, Arrow/Parquet) into Tier-1 `TensorData`.
* **Non-Goals / Forbidden Knowledge:** Zero changes to Tier-0 or Tier-1 (`TensorData.hpp` untouched). No uncertainty semantics in `DataManagerIO`—savers serialize generic 2D/3D `TensorData` cubes cleanly.

### Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `DataManagerIO` (`Numpy`) | `Tier 2` | **MODIFY:** `src/IO/formats/Numpy/tensordata/Tensor_Data_numpy.{hpp,cpp}` (N-D `.npy` save + 3D load) | `None` | `Tensor_Data_numpy.cpp` + IO tests |
| `DataManagerIO` (`CSV`) | `Tier 2` | **MODIFY:** `src/IO/formats/CSV/tensors/Tensor_Data_CSV.{hpp,cpp}` (guard silent 3D truncation + tidy long-form 3D save option) | `None` | `Tensor_Data_CSV.cpp` + IO tests |
| `DataManagerIO_Parquet` | `Tier 2` | **NEW:** `src/IO/formats/Parquet/tensors/Tensor_Data_Parquet.{hpp,cpp}` + `Tensor_Data_Parquet_Schema.{hpp,cpp}` + register in `ParquetFormatLoader.cpp` | `None` (already links `Arrow`/`Parquet` + `TensorData` via `DataManager`) | `Parquet` IO target + IO tests |

### Literal C++ Header Sketches (Google)

```cpp
// MODIFY: src/IO/formats/CSV/tensors/Tensor_Data_CSV.hpp
struct CSVTensorSaveFormat {
    CSVDelimiter delimiter;
    bool has_header = true;
    CSVPrecision precision;
    /// When true and tensor->ndim() == 3 ([K_slices, N_rows, C_cols]), emit tidy long-form rows:
    /// `slice,row,<col_0>,...,<col_{C-1}>`. When false, 3D tensors fail loudly instead of silently
    /// truncating slices 1..K-1.
    bool flatten_3d_long_form = false;
};

// NEW: src/IO/formats/Parquet/tensors/Tensor_Data_Parquet.hpp
struct ParquetTensorSaveFormat {
    ParquetCompression compression = ParquetCompression::Snappy;
    /// For 2D [N, C]: writes columns `row, <col_0>, ..., <col_{C-1}>`.
    /// For 3D [K, N, C]: writes tidy columnar table `slice, row, <col_0>, ..., <col_{C-1}>`.
};

struct ParquetTensorLoadFormat {
    /// If a `slice` column is present, reconstructs 3D [K, N, C] via TensorData::createFromArmadillo(arma::fcube).
};

[[nodiscard]] bool save(
        std::string const & filepath,
        TensorData const * tensor,
        ParquetTensorSaveFormat const & format = {});

[[nodiscard]] std::shared_ptr<TensorData> load(
        std::string const & filepath,
        ParquetTensorLoadFormat const & format = {});
```

### Small Independent Steps (`Steps 1.1–1.3`)
* [x] **Step 1.1 — 3D `.npy` Export & Round-Trip (`Tensor_Data_numpy.cpp`):** *Completed* — Full N-D C-order `.npy` save (zero-virtual-dispatch Armadillo/Dense fast paths + generic N-D odometer), 3D+ shape preservation + Fortran-order conversion on `load()`, 4 Catch2 tests passing (`test_data_manager_all`), and ad-hoc pilot verified (`N = 50,000`, `[64, 50000, 1]` 3.2M-float cube round-trip in ~69 ms net above LibTorch startup, 327.8 MB ASan peak RSS).
* [x] **Step 1.2 — Guard Silent 3D Truncation & Add Long-Form 3D CSV (`Tensor_Data_CSV.cpp`):** *Completed* — Rejects rank $\neq 2$ by default (eliminating silent 3D truncation), adds opt-in `CSVTensorSaveFormat::flatten_3d_long_form` emitting tidy `slice,row,<cols...>` rows (with zero-virtual-dispatch Armadillo fast paths for 2D/3D and `ParameterSchema` tooltip), Catch2 tests + `loader_registry` schema test passing (`test_data_manager_all`), and ad-hoc pilot verified (`3.2M`-row 3D CSV + `.npy` in `1.44 s` total under ASan, `329.1 MB` peak RSS, `+1.3 MB` over `.npy`-only).
* [x] **Step 1.3 — `TensorData` Parquet Saver & Loader (`src/IO/formats/Parquet/tensors/`):** *Completed* — Added `Tensor_Data_Parquet.{hpp,cpp}` (`std::expected` non-throwing C++23 `load()`, atomic `save()` with Armadillo column-major fast paths for 2D all-4-`RowType`s + 3D tidy `slice, row, <cols...>`), `Tensor_Data_Parquet_Schema`, `ParquetTableIO::readParquetTableAll`, and `ParquetFormatLoader` registration (`DM_DataType::Tensor`). Catch2 (`test_data_manager_all` + `DataManagerPipelineRunner_parquet_io`) and ad-hoc pilot verified (`3.2M`-row `[64, 50000, 1]` cube: `8.55 MB` Snappy vs. `12.80 MB` `.npy`, ~60 ms write / ~115 ms bit-exact reload above LibTorch startup under ASan).

---

## 3. Phase 2 — 3-Keypoint Nominal Angle Pipeline (`TensorDesign` Path A)

### Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Owning Modules & Tiers:**
  * **`NEURALYZER_GEOMETRY` (`Tier 0` — `src/CoreGeometry/include/CoreGeometry/angle.hpp`):** Pure math helper `angle_between_three_points(Point2D<float>, Point2D<float>, Point2D<float>)` (`0` new deps, pure geometry).
  * **`TransformsV2` (`Tier 2` — `src/TransformsV2/algorithms/TensorThreePointAngle/`):** Unary container transform `TensorData -> AnalogTimeSeries` reading 6 coordinate columns `(x1, y1, x2, y2, x3, y3)` and emitting one scalar angle per timestamp preserving `TimeIndexStorage` and `TimeFrame`.
  * **`TensorDesign` (`Tier 2` — `src/TensorDesign/Commands/BuildTensorDesign.{hpp,cpp}` + `register_tensordesign_commands.{hpp,cpp}`):** Headless `ICommand` wrapping existing `TensorDesign::parseDesignJson` + `registerDesignedTensor` (which already commits `"TensorDesign"` `OpNode`s with `slot 0` row source and `slots 1..k` column sources!).
* **Non-Goals / Forbidden Knowledge:** No ternary `FlatZipView` changes in `TransformsV2`; `src/Commands/` remains untouched (registration happens in `DataManagerPipelineRunner/main.cpp` matching `DataSynthesizer` and `DeepLearning`).

### Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `NEURALYZER_GEOMETRY` | `Tier 0` | **MODIFY:** `CoreGeometry/angle.hpp` (`angle_between_three_points`) | `None` | Geometry consumers only |
| `TensorDesign` | `Tier 2` | **NEW:** `TensorDesign/Commands/BuildTensorDesign.hpp`, `TensorDesign/register_tensordesign_commands.hpp` | `PRIVATE Commands` | `TensorDesign` + `DataManagerPipelineRunner` |
| `TransformsV2` | `Tier 2` | **NEW:** `TransformsV2/algorithms/TensorThreePointAngle/TensorThreePointAngle.hpp` + register in `RegisteredTransforms.cpp` | `None` (already links `NEURALYZER_GEOMETRY` & `TensorData`) | `TransformsV2` |
| `DataManagerPipelineRunner` | `Tier 2` (CLI) | `None` (`main.cpp` calls `register_tensordesign_commands()`) | `PRIVATE WhiskerToolbox::TensorDesign` | Single CLI executable |

### Literal C++ Header Sketches (Google)

```cpp
// MODIFY: src/CoreGeometry/include/CoreGeometry/angle.hpp
/// Unsigned interior angle in degrees [0, 180] at @p vertex between rays (vertex -> a) and (vertex -> c).
/// Returns std::nullopt if either ray has length <= eps (degenerate coincident keypoints).
[[nodiscard]] std::optional<float> angle_between_three_points(
        Point2D<float> a,
        Point2D<float> vertex,
        Point2D<float> c,
        float eps = 1e-6f);

// NEW: src/TensorDesign/Commands/BuildTensorDesign.hpp
namespace commands {
struct BuildTensorDesignParams {
    std::string design_json_path;    ///< Path to TensorDesignSpec JSON (or inline_design_json)
    std::optional<std::string> inline_design_json;
    std::optional<std::string> output_key_override;
};
class BuildTensorDesign final : public ICommand { /* wraps parseDesignJson + registerDesignedTensor */ };
} // namespace commands

// NEW: src/TensorDesign/register_tensordesign_commands.hpp
namespace Neuralyzer::TensorDesign {
void register_tensordesign_commands();
} // namespace Neuralyzer::TensorDesign

// NEW: src/TransformsV2/algorithms/TensorThreePointAngle/TensorThreePointAngle.hpp
namespace Neuralyzer::Transforms::V2::Examples {
struct TensorThreePointAngleParams {
    std::string x1_column = "kp1_x";
    std::string y1_column = "kp1_y";
    std::string x2_column = "kp2_x"; ///< Vertex X
    std::string y2_column = "kp2_y"; ///< Vertex Y
    std::string x3_column = "kp3_x";
    std::string y3_column = "kp3_y";
    bool signed_angle = false;       ///< false -> [0, 180] via atan2/dot; true -> (-180, 180]
};
/// Unary container transform: 2D time-indexed TensorData [N, >=6] -> AnalogTimeSeries preserving TimeIndexStorage & TimeFrame.
[[nodiscard]] std::shared_ptr<AnalogTimeSeries> tensorThreePointAngle(
        TensorData const & input,
        TensorThreePointAngleParams const & params,
        ComputeContext const & ctx);
} // namespace Neuralyzer::Transforms::V2::Examples
```

### Alternatives Considered & Small Steps (`Steps 2.1–2.2`)
* **Alternatives Considered:**
  * *Selected (Path A):* `TensorDesign` assembles `(kp1, kp2, kp3)` into a 6-column `TensorData`, followed by unary `TensorThreePointAngle`. Keeps `TransformsV2` clean and gives us a reusable headless `BuildTensorDesign` command.
  * *Deferred:* Path B (binary `PointsToLine` + `LineVertexAngle`) and Path C (ternary `FlatZipView` in `TransformsV2`) can be added later without changing `Diagnostics` or `ShadowDagEvaluator`.
* [x] **Step 2.1 — `BuildTensorDesign` Command + Registration:** *Completed* — Implemented `BuildTensorDesign` (`output_key`, `design_json_path` / `inline_design_json`, `output_time_key`, `materialize`), `BuildTensorDesignUIHints`, `register_tensordesign_commands()` wired into `DataManagerPipelineRunner/main.cpp`, Catch2 tests (`test_tensor_design_all` + all 9 `DataManagerPipelineRunner_*` tests passing), and **Gate 2** verified in the ad-hoc pilot (`24.7 ms` net at $N = 200$; `575 ms` net at $N = 50{,}000$ under ASan).
* [x] **Step 2.2 — `angle_between_three_points` + `TensorThreePointAngle`:** *Completed* — Implemented pure `angle_between_three_points` in `CoreGeometry/angle.{hpp,cpp}` + unit tests (`angle.test.cpp`), unary `TensorData -> AnalogTimeSeries` `TensorThreePointAngle` in `TransformsV2` (zero-copy Armadillo column-span fast path, Dense/Lazy fallback, schema annotations, `RunTransformsV2Pipeline` `"TensorData"` support, 2-hop provenance Catch2 test), and **Gate 3** verified in the ad-hoc pilot (`max_angle_err_deg = 7.7e-6 deg` at $N=200$ / `8.1e-6 deg` at $N=50{,}000$; `42.9 ms` net at $N=200$, `601.2 ms` net at $N=50{,}000$ under ASan).

---

## 4. Phase 3 — Level-1 Uncertainty Propagation (Stepwise: `EnsembleTensor` First, Then `IntervalTensor`)

### Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)
* **Iterative Variant Strategy (Path 1):** Rather than stubbing unused Level-3 representations (`SigmaPointTensor`) or wiring two propagation strategies before the first end-to-end result runs, Phase 3 takes **`EnsembleTensor` through the full vertical slice first (`Steps 3.1–3.3`, Gates 4–5a)** with `using PropagatedUncertainty = std::variant<EnsembleTensor>;`, then adds **`IntervalTensor` (`Step 3.4`, Gate 5b)** as a second variant member using first-order coordinate-wise perturbation (Delta method). `SigmaPointTensor` is deferred until Level 3.
* **Owning Modules & Tiers:**
  * **`DiagnosticsContracts` (`Tier 2` Interface — `src/Diagnostics/Contracts/PropagatedUncertainty.hpp`):** Lean `std::variant<...>` backed by 3D `TensorData` (`[K_slices, N_rows, C_features]`) + 2D `nominal` `TensorData` (`[N_rows, C_features]`). Depends only on `WhiskerToolbox::TensorData` + `WhiskerToolbox::Entity` + STL so future plotting/UI/export consumers can inspect uncertainty without pulling in `DataManager`, `TransformsV2`, or `ShadowDagEvaluator`.
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/`):**
    * `Uncertainty/UncertaintyStore.{hpp,cpp}`: External `(VersionedEntityId, source_label) -> PropagatedUncertainty` sidecar (`0 B` on Tier-1 objects; survives `RenameData`; auto-misses when `edit_version` bumps).
    * `Consumers/UncertaintyConsumers.{hpp,cpp}`: `std::visit` consumers (`extractBounds`, `extractStandardError`, `estimateBias`, `materializeSummaryTensor2D`) operating directly on contiguous Armadillo `flatData()` slices with zero per-element virtual calls.
    * `ShadowDag/CompiledShadowDag.{hpp,cpp}`: Strategy-agnostic, noise-agnostic provenance subgraph compiler + single-pass `evaluateOnce(OverlayPayloadProvider &)` over `"TensorDesign"` (`slot 0..k`) and unary `TransformsV2` `OpNode`s (`0` `DataManager` clones, `0` `EntityRegistry` slots).
    * `Perturbations/GaussianPerturbation.{hpp,cpp}`: Focused per-container isotropic Gaussian helpers (`PointData`, `AnalogTimeSeries`, 2D `TensorData`) + `RootNoiseModel` variant.
    * `Propagation/MonteCarloPropagator.{hpp,cpp}`: Deterministic $K$-draw Monte Carlo strategy driving `CompiledShadowDag` into `EnsembleTensor` (later sibling: `DeltaIntervalPropagator` → `IntervalTensor`).
    * `register_diagnostics_commands.{hpp,cpp}`: Registers `PropagateUncertainty` command into `CommandRegistry`, wired into `DataManagerPipelineRunner/main.cpp`.
* **Non-Goals / Forbidden Knowledge:** No edits to `JsonPipelineValidator.cpp` (`schema_version: 2` validates `commands[]` dynamically); no edits to `src/Commands/`, `src/Entity/`, `src/DataObjects/`, `src/DataManager/`, or `src/WhiskerToolbox/`; no `SigmaPointTensor` in Level 1.

### Layering & Build-Graph Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `DiagnosticsContracts` | `Tier 2` (Interface) | **NEW:** `Diagnostics/Contracts/PropagatedUncertainty.hpp` | `INTERFACE WhiskerToolbox::TensorData WhiskerToolbox::Entity` | Leaf interface target |
| `Diagnostics` | `Tier 2` | **NEW:** `Uncertainty/UncertaintyStore.hpp`, `Consumers/UncertaintyConsumers.hpp`, `ShadowDag/ShadowDagEvaluator.hpp`, `register_diagnostics_commands.hpp` | `PUBLIC DiagnosticsContracts`, `PUBLIC DataManager` *(Step 3.2+)*, `PUBLIC TransformsV2` *(Step 3.2+)*, `PUBLIC WhiskerToolbox::TensorDesign` *(Step 3.2+)*, `PRIVATE Commands` *(Step 3.3+)*, `PRIVATE spdlog::spdlog` | `Diagnostics` + `DataManagerPipelineRunner` + `test_diagnostics` |
| `DataManagerPipelineRunner` | `Tier 2` (CLI) | `None` (`main.cpp` calls `register_diagnostics_commands()` in Step 3.3) | `PRIVATE WhiskerToolbox::Diagnostics` | Single CLI executable |
| `test_diagnostics` | `Test` | **NEW:** `PropagatedUncertainty.test.cpp`, `ShadowDagEvaluator.test.cpp`, `KeypointAnglePilot.test.cpp` | `PRIVATE WhiskerToolbox::TensorData`, `PRIVATE WhiskerToolbox::Entity` *(Step 3.1)*; `+ DataManager`, `TransformsV2` (`--whole-archive`), `TensorDesign`, `Commands` *(Steps 3.2–3.3)* | Single leaf test binary |

### Literal C++ Header Sketches (Google)

```cpp
// NEW (Step 3.1): src/Diagnostics/Contracts/PropagatedUncertainty.hpp
namespace Neuralyzer::Diagnostics {

/// Distribution of K propagated draws (Monte Carlo, quasi-Monte Carlo, bootstrap).
/// Layout: `draws` is a 3D TensorData [K_draws, N_rows, C_features] (Armadillo cube
/// `(N_rows, C_features, K_draws)` so each (slice, col) is contiguous float[N_rows]).
/// `nominal` is a 2D TensorData [N_rows, C_features] carrying RowDescriptor & TimeFrame.
struct EnsembleTensor {
    std::shared_ptr<TensorData const> draws;
    std::shared_ptr<TensorData const> nominal;
    std::size_t n_degenerate_draws = 0; ///< Non-finite / degenerate cells encountered
};

// Step 3.1 starts with a single-alternative variant; Step 3.4 adds `IntervalTensor`
// (first-order coordinate-wise Delta-method bounds [3, N_rows, C_features]) cleanly
// so every std::visit consumer is checked at compile time.
using PropagatedUncertainty = std::variant<EnsembleTensor>;

[[nodiscard]] bool isValid(PropagatedUncertainty const & u) noexcept;
[[nodiscard]] std::shared_ptr<TensorData const> nominalTensor(PropagatedUncertainty const & u) noexcept;
[[nodiscard]] std::shared_ptr<TensorData const> rawCubeTensor(PropagatedUncertainty const & u) noexcept;

} // namespace Neuralyzer::Diagnostics

// NEW (Step 3.1): src/Diagnostics/Uncertainty/UncertaintyStore.hpp
namespace Neuralyzer::Diagnostics {

/// External sidecar keyed by exact (EntityId, edit_version, source_label).
/// Zero bytes on Tier-1 objects; survives RenameData; auto-invalidates on mutation.
class UncertaintyStore {
public:
    void put(VersionedEntityId target, std::string source_label, PropagatedUncertainty uncertainty);
    [[nodiscard]] std::optional<PropagatedUncertainty> get(
            VersionedEntityId target, std::string_view source_label) const;
    [[nodiscard]] std::vector<std::pair<std::string, PropagatedUncertainty>> listFor(
            VersionedEntityId target) const;
    std::size_t pruneStale(EntityId container_id, std::uint32_t current_version);
    void eraseContainer(EntityId container_id);
    void clear();
    [[nodiscard]] std::size_t size() const noexcept;
};

} // namespace Neuralyzer::Diagnostics

// NEW (Step 3.1): src/Diagnostics/Consumers/UncertaintyConsumers.hpp
namespace Neuralyzer::Diagnostics {

struct BoundsSummary {
    std::vector<float> nominal;
    std::vector<float> lower;
    std::vector<float> upper;
    double confidence_level = 0.95;
};

[[nodiscard]] std::optional<BoundsSummary> extractBounds(
        PropagatedUncertainty const & uncertainty,
        std::size_t feature_col = 0,
        double confidence_level = 0.95);

[[nodiscard]] std::optional<std::vector<float>> extractStandardError(
        PropagatedUncertainty const & uncertainty,
        std::size_t feature_col = 0);

/// Returns E[f(X)] - f(E[X]) for distribution-backed variants (EnsembleTensor),
/// or std::nullopt for endpoint-only variants (IntervalTensor added in Step 3.4).
[[nodiscard]] std::optional<std::vector<float>> estimateBias(
        PropagatedUncertainty const & uncertainty,
        std::size_t feature_col = 0);

/// Materialize a standard 2D TensorData summarizing feature @p feature_col with columns:
/// ["nominal", "lower", "upper", "sd"] (+ "bias" when estimateBias(u).has_value()),
/// preserving nominal's RowDescriptor & TimeFrame for direct CSV/Parquet saves[].
[[nodiscard]] std::optional<std::shared_ptr<TensorData>> materializeSummaryTensor2D(
        PropagatedUncertainty const & uncertainty,
        std::size_t feature_col = 0,
        double confidence_level = 0.95);

} // namespace Neuralyzer::Diagnostics

// NEW (Step 3.3): src/Diagnostics/register_diagnostics_commands.hpp
// JSON parameters for `PropagateUncertainty` inside commands[] (zero schema_version 2 changes):
namespace commands {
struct RootNoiseSpec {
    std::string data_key;            ///< e.g. "kp1", "kp2", "kp3"
    double isotropic_sd = 1.0;       ///< Gaussian SD in native units (px for PointData)
};

struct PropagateUncertaintyParams {
    std::string target_key;          ///< Derived container key in DataManager (e.g. "joint_angle")
    std::string strategy = "ensemble"; ///< Step 3.3: "ensemble"; Step 3.4 adds "interval"
    std::size_t num_draws = 64;      ///< Used when strategy == "ensemble"
    std::uint64_t seed = 42;
    double confidence_level = 0.95;
    std::vector<RootNoiseSpec> root_uncertainties;
    std::string output_summary_key;  ///< Registered 2D TensorData [N, 4-5] (savable via saves[] CSV/Parquet)
    std::optional<std::string> output_draws_key; ///< Optional 3D TensorData [K, N, C] (savable via saves[] NPY/Parquet)
};
} // namespace commands
```

### Alternatives Considered (Why `EnsembleTensor` First & Delta-Method `IntervalTensor` Second)
* **Why start with `EnsembleTensor` alone (Path 1)?**
  * For 3 2D keypoints (6 coordinate inputs), naive all-plus / all-minus endpoint shifts **rigidly translate the entire triangle** ($\Delta\theta = 0^\circ$), and evaluating all $2^6 = 64$ hypercube corners costs as much as 64 Monte Carlo draws while inflating circular Gaussian radii by $\sqrt{6}$.
  * `EnsembleTensor` (independent isotropic Gaussian Monte Carlo draws) has zero geometric ambiguity for multi-keypoint inputs, immediately exercises Phase-1 3D `[K, N, 1]` `.npy`/`.parquet` export end-to-end, and yields concrete per-draw timing/RSS benchmarks before adding a second strategy.
* **Why add Delta-method `IntervalTensor` in Step 3.4?**
  * First-order coordinate-wise finite differences ($2d = 12$ central-difference passes across the 6 keypoint coordinates, combined by RSS: $\sigma_\theta = \sqrt{\sum_i (\frac{\partial\theta}{\partial x_i}\sigma_i)^2}$) is the statistically valid cheap alternative for multi-input nonlinear functions.
  * Comparing linearized `IntervalTensor` (symmetric bounds that can spill outside $[0^\circ, 180^\circ]$ near straight/folded joints, `estimateBias() == std::nullopt`) against `EnsembleTensor` (naturally bounded, asymmetric CI, nonzero Jensen bias) also directly proves the value of the `std::variant` + `std::visit` split.
* **Rejected for Phase 3:** Stubbing `SigmaPointTensor` before Level 3 needs it.

### Stepwise Independent Steps (`Steps 3.1–3.4`)
* [x] **Step 3.1 — `DiagnosticsContracts` (`EnsembleTensor`) + `UncertaintyStore` + `UncertaintyConsumers`:** *Completed* — Added lightweight Tier-2 `DiagnosticsContracts` static library (`src/Diagnostics/Contracts/PropagatedUncertainty.{hpp,cpp}`, forward-declaring `TensorData` with `PRIVATE WhiskerToolbox::TensorData`), version-keyed `UncertaintyStore` (`src/Diagnostics/Uncertainty/UncertaintyStore.{hpp,cpp}`), contiguous Armadillo/Dense `std::visit` consumers (`src/Diagnostics/Consumers/UncertaintyConsumers.{hpp,cpp}`: type-7 quantiles, Welford `ddof=1` SD, `estimateBias`, NaN-tolerant per-row reduction, and 5-column `materializeSummaryTensor2D` preserving all 4 `RowType`s), and Catch2 unit tests (`test_diagnostics_all` passing).
* [x] **Step 3.2 — `CompiledShadowDag` + `GaussianPerturbation` + `MonteCarloPropagator`:** *Completed* — Split shadow replay into three orthogonal modules with narrow forward-declared headers: strategy-agnostic `CompiledShadowDag` (`src/Diagnostics/ShadowDag/CompiledShadowDag.{hpp,cpp}`, PIMPL), per-container `GaussianPerturbation` (`src/Diagnostics/Perturbations/GaussianPerturbation.{hpp,cpp}` + `RootNoiseModel` variant), and `MonteCarloPropagator` (`src/Diagnostics/Propagation/MonteCarloPropagator.{hpp,cpp}`). Verified **Gate 4** in `tests/Diagnostics/MonteCarloPropagator.test.cpp` (`test_diagnostics_all` passing in `0.41 s`).
* [x] **Step 3.3 — `PropagateUncertainty` Command + `DataManagerPipelineRunner` Wiring — Gate 5a:** *Completed* — Implemented `PropagateUncertainty` (`src/Diagnostics/Commands/PropagateUncertainty.{hpp,cpp}`, `PropagateUncertaintyUIHints.hpp`), `register_diagnostics_commands.{hpp,cpp}` wired into `DataManagerPipelineRunner/main.cpp`, generic `output_*_key` (excluding `output_time_key`) producer-key detection in `JsonPipelineValidator.cpp`, Catch2 tests (`PropagateUncertaintyCommand.test.cpp`, `10/10` passing across `test_diagnostics_all` + `DataManagerPipelineRunner_*`), and **Gate 5a** verified in the ad-hoc pilot (`19.0 ms` at $N=200, K=64$; `762.5 ms` at $N=50\text{k}, K=16$; `2727.6 ms` at $N=50\text{k}, K=64$; **`3.58x`** scaling ratio under ASan).
* [x] **Step 3.4 — `IntervalTensor` Extension via Coordinate-Wise Delta Method — Gate 5b:** *Completed* — Added `IntervalTensor` (`[3, N, C]` bounds) to `PropagatedUncertainty`, `IntervalTensor` arms in `UncertaintyConsumers` (`estimateBias() == std::nullopt`, 4-column `materializeSummaryTensor2D`), `CoordinateShiftPerturbation`, `DeltaIntervalPropagator` (reusing `CompiledShadowDag` unchanged), `strategy: "interval"` in `PropagateUncertainty`, Catch2 tests (`DeltaIntervalPropagator.test.cpp`, `10/10` passing), and **Gate 5b** verified side-by-side in the ad-hoc pilot (`2.23 ms` at $N=200$, `265.5 ms` at $N=50\text{k}$ — **`10.48×` faster** than `K=64` ensemble under ASan; `row0_interval_lower = -6.15°` vs. `row0_ensemble_lower = +0.28°`, `bias = +1.54°`).

---

## 5. Phase 4 — Ad-Hoc Pilot Validation & Graduation to Quarto Documentation

1. **Run the untracked ad-hoc pilot (`Gate 6`):**
   * Inspect the Python (`uv` + `matplotlib`) comparison of **Nominal** vs. **`IntervalTensor`** vs. **`EnsembleTensor`** across the joint sweep (including near $0^\circ / 180^\circ$ where `IntervalTensor` misses the nonlinear mean shift captured by `EnsembleTensor`).
   * Verify 3D `.npy` and `.parquet` outputs load cleanly in Python (`numpy`, `pyarrow`) and R (`arrow::read_parquet()`).
2. **Graduate to version-controlled docs:**
   * Once the JSON format and figures feel right, graduate the ad-hoc script into `docs/learning-resources/uncertainty/cross_step_measurement_propagation.qmd` (rendered locally with Quarto `freeze: auto`) and add a lightweight `--validate` + execution Catch2 test covering the exact JSON workflow.

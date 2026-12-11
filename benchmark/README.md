# WhiskerToolbox Performance & Complexity Regression Suite

Enabled via `-DENABLE_BENCHMARK=ON`. Designed to run locally in **under 10 seconds** and catch accidental $O(N) \to O(N^2)$ memory, copy, and CPU regressions without fragile absolute wall-clock thresholds.

## Two Complementary Layers

### 1. Deterministic Allocation & Transfer Contracts (`benchmark_contracts`)
- **Framework:** Catch2 + thread-local `operator new` hook (`common/AllocationCounter.hpp`) + `CountedValue`.
- **Zero timing noise** — enforces three kinds of deterministic invariants:
  - **Scaling ratios ($N \to 10N$):** Catches $O(N) \to O(N^2)$ reallocation and element-transfer bugs.
  - **Zero-allocation contracts (`alloc_count == 0`):** Guarantees steady-state hot read/query/lazy-view paths never touch the heap.
  - **Per-element & fixed-output byte budgets:** Catches constant-factor memory bloat (e.g. accidental 2× buffer copies) that ratio checks miss.
- **Run via CTest:**
  ```bash
  cmake --build --preset my-clang-release --target benchmark_contracts
  ctest --preset my-clang-release -R "benchmark_contracts" --output-on-failure -V
  ```

### 2. Fast Asymptotic Scaling Benchmarks (`benchmark_scaling`)
- **Framework:** Google Benchmark (`->Complexity()`) + `check_complexity.py`.
- Sweeps $N \in [64, 16384]$ (`RangeMultiplier(4)`) with `--benchmark_min_time=0.05s` and verifies every benchmark's fitted Big-O class stays within its allowed ceiling (catches CPU-only $O(N^2)$ regressions that do not allocate memory, including expensive per-insert `assert()` checks).
- **Build & verify in one step:**
  ```bash
  cmake --build --preset my-clang-release --target run_complexity_benchmarks
  ```
- **Or run directly with console output:**
  ```bash
  ./out/build/Clang/Release/benchmark/benchmark_scaling --benchmark_min_time=0.05s
  ```

### 3. Single-Source-of-Truth Doxygen Contracts & Live Scorecard
- Performance expectations live once in `src/` header Doxygen comments using brace-free aliases (safe for Doxygen → Doxybook2 → Quarto):
  ```cpp
  /// @perf_role IO::Binary::AnalogTimeSeries::load
  /// @perf_time NlgN
  /// @perf_alloc linear_bytes max_bytes_per_elem=10
  ```
- **Layer 1 (`ctest`):** `benchmark/perf_contracts.py` automatically generates `PerfContracts.gen.hpp` at build time (write-if-changed), and `DataObjectsContracts.test.cpp` / `IOContracts.test.cpp` assert directly against those `constexpr` constants.
- **Layer 2 (`run_complexity_benchmarks`):** `benchmark/check_complexity.py` reads `@perf_time` directly from headers via `// @covers` annotations.
- **Live Scorecard (`benchmark_report`):** Runs `benchmark_contracts` into XML and prints the side-by-side DataObjects & IO contract tables (non-blocking):
  ```bash
  cmake --build --preset my-clang-release --target benchmark_report
  ```

## Adding a New Target

1. **Declare the contract in the header:** Add `@perf_role`, `@perf_time`, and `@perf_alloc` inside a `/** @brief ... */` Doxygen block on the target API.
2. **Allocation / copy contract:** Add a `TEST_CASE` under `benchmark/contracts/` annotated with `// @covers <RoleId>`, reading its thresholds from `wt_benchmark::perf_contracts::<RoleId_With_Underscores>`.
3. **Time scaling contract:** Add a `BENCHMARK(...)` under `benchmark/scaling/` annotated with `// @covers <RoleId>` using `->RangeMultiplier(4)->Range(64, 16384)->Complexity()` and `state.SetComplexityN(n)`. Its ceiling is pulled automatically from `@perf_time`.
4. **Always attach an `EntityRegistry`:** When benchmarking `PointData`, `LineData`, `MaskData`, or digital series, call `setIdentityContext("bench_key", &registry)` so every entry receives a unique `EntityId` (matching real `DataManager` workloads rather than colliding on `EntityId(0)`).

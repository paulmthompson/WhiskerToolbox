---
name: benchmarking-and-profiling
description: >-
  Performance benchmarking, CPU/heap/causal profiling (Google Benchmark, Linux perf/Hotspot,
  Heaptrack, llvm-mca, Coz), compile-time trace analysis (ClangBuildAnalyzer), and deep static
  analysis (IWYU, cppcheck, Infer) for WhiskerToolbox. Activate whenever the user asks to
  benchmark alternatives, profile CPU or memory, analyze assembly/vectorization, diagnose
  compile times, or run deep static analysis.
---

# Benchmarking, Profiling, & Deep Analysis Playbook

Choose the workflow below that matches the question being investigated. Always use CMake presets when configuring or building targets (see `AGENTS.md`).

---

## 1. Ad-Hoc Benchmarks (Design Comparison / Algorithm Selection)

Use when comparing implementation alternatives (e.g., SoA vs. AoS, lookup data structures, loader strategies):

1. **Establish a physical baseline:** Measure minimal ground truth first (e.g., raw memcpy, sequential array scan, or raw file read) so candidates are compared against hardware limits rather than only against each other.
2. **Use Google Benchmark (`ENABLE_BENCHMARK=ON`):** Reference `benchmark/` for examples and `cmake/BenchmarkUtils.cmake` for `add_selective_benchmark()`. Throwaway comparison benchmarks do not need to be committed once findings are recorded.
3. **Document results:** Record the winner, margin, input sizes, compiler, preset, and hardware in `docs/developer/benchmark/`.

## 2. Regression Benchmarks (Google Benchmark Suite)

Use for finalized hot-path algorithms needing ongoing regression tracking:

- Gated behind `ENABLE_BENCHMARK=ON` with per-benchmark toggles (`BENCHMARK_<NAME>=ON`).
- Existing benchmarks live in `benchmark/` using fixtures from `benchmark/fixtures/BenchmarkFixtures.hpp`.
- Register stress binaries via `add_selective_benchmark(... STRESS_ONLY ...)` in `benchmark/CMakeLists.txt` (following `benchmark/ScatterPlotViewInteraction.benchmark.cpp`), and use `record_benchmark_baselines` / `check_benchmark_regressions` for Heaptrack allocation gates.

---

## 3. Profiling-Driven Optimization

Use when optimizing an existing implementation rather than selecting between designs.

### CPU Profiling (`perf` / `Hotspot`)
```bash
perf record -g ./out/build/Clang/Release/WhiskerToolbox
hotspot perf.data
```
For terminal analysis, use `perf report`, `perf annotate`, and `perf stat -e cache-misses` to locate hot functions, unexpected call counts, and cache misses.

### Heap & Allocation Profiling (`Heaptrack`)
```bash
tools/heaptrack/build/bin/heaptrack ./out/build/Clang/Release/WhiskerToolbox
heaptrack_print heaptrack.*.gz   # terminal summary
heaptrack_gui heaptrack.*.gz     # GUI visualization
```
Inspect temporary allocations inside per-frame/per-element loops and peak RSS.

### Disassembly & Throughput Analysis (`objdump` / `llvm-mca`)
Benchmark targets enable `-save-temps=obj -fverbose-asm` via `configure_benchmark_for_profiling()`:
```bash
objdump -d -C -S ./executable | less
llvm-mca -mcpu=native < snippet.s
```
For Clang loop-vectorization reports, enable `ENABLE_OPTIMIZATION_REPORTS` (`-fsave-optimization-record`, visualized via `optview2`, `.github/workflows/optview2.yml`). Because optimization records generate large output, prefer targeted `perf` / `objdump` first.

### Causal Profiling (`Coz`)
Use [Coz](https://github.com/plasma-umass/coz) when `perf` shows diffuse hotspots and you want to identify which speedup actually improves end-to-end throughput or latency:
- Build with debug symbols in release mode (`linux-clang-relwithdebinfo`).
- Instrument target points with `COZ_PROGRESS` or `COZ_BEGIN` / `COZ_END`, then run:
  ```bash
  coz run --- ./executable
  ```

---

## 4. Build-Time & Deep Static Analysis Tools

| Tool | Purpose | Invocation Pattern |
| :--- | :--- | :--- |
| **ClangBuildAnalyzer** | Diagnose slow header instantiations & template compile times | `tools/ClangBuildAnalyzer/build/ClangBuildAnalyzer --start out/build/Clang/Release`<br>Rebuild with `-ftime-trace`, then `--all ... trace.bin` and `--analyze trace.bin` |
| **IWYU** (`include-what-you-use`) | Header dependency hygiene | `include-what-you-use src/path/file.cpp [compile_commands flags]` |
| **cppcheck** | Bug & performance static analysis | `cppcheck --enable=warning,performance --suppress=missingIncludeSystem src/path/file.cpp` |
| **Infer** | Deep interprocedural null/leak/race analysis | `infer run --compilation-database out/build/Clang/Release/compile_commands.json` |

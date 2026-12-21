---
name: code-review
description: >-
  Structured C++23 and Qt6 code review rubric for WhiskerToolbox covering preconditions,
  ownership and callback lifetimes, thread safety, error-handling conventions, algorithmic
  boundary cases, API design, and 4-tier architectural layering. Activate whenever the user
  asks to review, audit, or critique C++ headers, implementations, or diffs.
---

# C++23 & Architectural Code Review Workflow

When asked to review code, focus on structural, semantic, and lifetime concerns that automated tools (`clang-tidy`, `clang-format`, `cppcheck`, `Infer`) cannot catch. Do **not** flag formatting, naming, or simple lint issues handled by tooling. Inspect callers and callees of the code under review as needed to verify contracts.

Produce a structured report of findings (numbered, with severity: **critical**, **warning**, **suggestion**). When asked to review *and* fix, apply the fixes directly rather than leaving inline reporting comments in the source code.

---

## 1. Architectural Layering & Seam Audit

Check modified `.hpp` files and `CMakeLists.txt` against the 4-tier library hierarchy in `AGENTS.md`:

- **Upward Vocabulary Leakage:** Does a lower-tier header (especially Tier-0 libraries like `ParameterSchema`, `TimeFrame`, `CoreGeometry`, `ObserverData`) mention concepts, enums, or workflows owned by upper tiers (`DataManager`, `Diagnostics`, `TransformsV2`, Qt UI)?
- **Test / Benchmark Leakage:** Does any file under `src/` define types, enums, or struct members whose sole consumer is under `tests/` or `benchmark/`? Flag and invert using a test-side sidecar table or generic interceptor callback.
- **Closed Flags vs. Open Extension Seams:** Did the code add subsystem-specific booleans or closed `enum`s to a shared base descriptor where an open extension point (`FieldAnnotations`, `SelfDescribingFieldType`, external sidecar registry, or caller-injected policy) should be used?
- **Clean-Deletion Test:** If this feature were deleted tomorrow, would lower-tier headers have to be edited?

## 2. Preconditions and Postconditions

For every public method and free function in the files under review:

- **Document:** Ensure `@pre` and `@post` Doxygen tags exist in the header for non-trivial preconditions. Preconditions already enforced by the type system (e.g., `std::string_view` non-nullability or strong types like `SampleRateHz`) do not need redundant `@pre` tags.
- **Enforce at compile time** where possible using `static_assert` or C++20/23 `concept` constraints:
  ```cpp
  static_assert(std::is_trivially_copyable_v<T>, "T must be trivially copyable for memcpy");
  ```
- **Enforce at runtime** in debug builds with `assert()` as the first statement in the function body matching the `@pre` tag:
  ```cpp
  /// @pre data must not be empty
  void process(std::span<float const> data) {
      assert(!data.empty() && "process: data must not be empty");
      // ...
  }
  ```
- Do **not** add runtime precondition checks that duplicate compile-time type guarantees.

## 3. Ownership and Lifetime

- **Raw pointers:** Verify ownership semantics are documented (`@param` noting non-owning observation vs. lifetime requirements).
- **Observer & callback lifetimes:** Whenever `ObserverData` callbacks or `std::function` lambdas are registered, verify captured `this` or references cannot dangle and that `CallbackID` is unregistered in destructors.
- **`shared_ptr` vs. `unique_ptr`:** Flag `std::shared_ptr` usage that does not genuinely require shared ownership (prefer value types, references, or `std::unique_ptr`).

## 4. Thread Safety

- Verify thread-safety guarantees are documented on types/functions reachable from worker threads (`"thread-safe"`, `"not thread-safe — caller must synchronize"`, `"thread-safe for concurrent reads"`).
- Check for unprotected shared mutable state, particularly around `DataManager`, `ObserverData` (which is non-thread-safe), and lazy caches.

## 5. Error Handling Consistency

- **Library, compute, and data-processing code (Tiers 0–2):** Must **not** throw exceptions for recoverable runtime failures. Return `std::optional<T>`, `std::expected`, or typed result/error structs, log diagnostics with `spdlog` when appropriate, and reserve `assert()` for programming bugs.
- **Caller checks:** Verify callers check `std::optional` / result status before dereferencing (no unchecked `.value()`).
- **UI / Qt widget layer (Tier 3):** Exceptions are acceptable only at UI boundaries for signaling user-facing errors.

## 6. Algorithmic & Temporal Correctness

- Trace boundary inputs: empty containers (`0` elements/frames), single-element series, duplicate timestamps, and `int64_t` overflow limits.
- **Temporal strong types:** Check for off-by-one errors in interval bounds and `TimeFrameIndex` arithmetic, and flag any cross-object API passing raw `TimeFrameIndex` across potentially distinct `TimeFrame` clocks instead of `ClockTicks`.
- For numerical/statistical code, check NaN/Inf handling, zero-variance denominators, and float precision loss.

## 7. API Design & Comment Hygiene

- Does the function name accurately reflect behavior and cost?
- Flag functions mixing read queries with hidden state mutation.
- Check whether default parameter values are safe or could mask bugs (e.g., silent clock mismatches).
- **Timeless Doxygen & Comments:** Flag ephemeral roadmap, milestone, or refactor-history labels (`"Phase S3"`, `"Step 2.4a"`, `"Cohort 3"`, `"Wave 1"`, `"Track B"`, `"moved from X in Phase 2"`) in Doxygen comments, inline comments, `static_assert` strings, `CMakeLists.txt`, and `TEST_CASE` titles. Comments must describe timeless behavior and invariants rather than implementation timelines.

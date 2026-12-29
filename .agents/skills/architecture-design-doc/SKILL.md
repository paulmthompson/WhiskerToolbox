---
name: architecture-design-doc
description: >-
  Standards and template for authoring or revising WhiskerToolbox architecture documents (.qmd),
  multi-phase roadmaps (.md), and implementation plans (combining Parnas module secrets, LLVM
  CMake layering tables, and Google literal C++ header sketches). Activate whenever drafting,
  updating, or reviewing a design doc, roadmap, RFC, or multi-step architectural plan.
---

# Architecture Design Docs & Roadmaps (Parnas + LLVM + Google Style)

Prose paragraphs hide bad coupling because prose flattens *which file and tier owns a symbol*. Whenever drafting or updating a design doc (`docs/developer/**/*.qmd`), a roadmap (`*roadmap*.md`), or an implementation plan that introduces or modifies public interfaces, follow the four rules below instead of writing prose "word-salad" lists of fields and enums.

---

## Required Structure for Every Proposed Feature or Phase

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas Style)
State in 2–4 bullets:
- **Owning Module & Tier (`Tier 0–3` or `tests/`, per `AGENTS.md`):** Which library owns the new logic, and **what design secret it hides** (what can change internally without recompiling other modules).
- **Non-Goals / Forbidden Knowledge:** Explicitly state what lower-tier libraries will **not** learn or depend on (e.g., *"`ParameterSchema` remains unaware of `Diagnostics` priors, `DataManager` keys, and test fuzzers"*).

### 2. Layering & Build-Graph Delta Table (LLVM RFC Style)
Lead every design or phase with an explicit table of **every touched CMake target** (if a lower-tier library is untouched, omit it or mark `None`—any upward dependency or Tier-0 edit must stand out immediately):

| CMake Target | Tier | Public `.hpp` Surface / Includes Added | `target_link_libraries` Delta | Rebuild Blast Radius |
| :--- | :---: | :--- | :--- | :--- |
| `<TargetName>` | `0 / 1 / 2 / 3 / Test` | Exact new types or `#include`s (avoid heavy headers like `<rfl/json.hpp>` in public `.hpp`s) | `+ <Dep>` or `None` | Leaf target only vs. wide fan-out |

Check before proceeding:
1. Does the CMake link graph remain a strict downward DAG (`Tier 3 -> Tier 2 -> Tier 1 -> Tier 0`)?
2. Zero `tests/` or `benchmark/` vocabulary inside `src/`?
3. If memory-sensitive (`Entity`, `DataObjects`), state the per-element byte cost (`0 B` on hot SoA buffers unless justified).

### 3. Literal C++ Header Sketches Grouped by Exact File Path (Google C++ Design Doc Style)
**Never** summarize new struct members, enum enumerators, or method signatures as a prose list of identifiers in a paragraph. Show compact, literal C++ declarations grouped under exact repository paths (`// NEW:` or `// MODIFY:`):

```cpp
// MODIFY: src/Path/To/ExistingHeader.hpp
// (Brief 1-line note on why this header is the right seam)
struct ExistingDescriptor {
    FieldAnnotations annotations; // open extension bag; 0 consumer-specific enums
};

// NEW: src/UpperModule/NewFeature.hpp
namespace Neuralyzer::UpperModule {
class FeatureRegistry {
public:
    void registerPolicy(std::string key, PolicySpec spec);
};
} // namespace Neuralyzer::UpperModule
```

- Annotate non-obvious ownership, thread-safety, and temporal units (`ClockTicks` vs. internal `TimeFrameIndex`) right in the sketch.
- Keep implementation prose brief—describe invariants and dataflow, not line-by-line `.cpp` control flow.

### 4. Alternatives Considered (Mandatory When Touching Shared Libraries)
Whenever a proposal modifies an existing shared library in `Tier 0` or `Tier 1` (or adds fields to a shared descriptor like `ParameterFieldDescriptor`, `CommandInfo`, `TransformMetadata`, or `DataManager`), include a short **Alternatives Considered** bullet answering:
- *Could this be expressed via an external sidecar registry ("typeclass" table) in the consuming library, a caller-injected policy/interceptor callback, a self-describing `FieldTypes.hpp` wrapper, or an open `FieldAnnotations` tag instead?*
- If an external/injected pattern works, **prefer the decoupled pattern** and list the lower-tier modification as the *Rejected* alternative.

---

## Keeping Active Roadmaps Compact

Long multi-phase roadmaps quickly consume LLM context windows:
- Keep the active `*roadmap.md` focused on **active architectural invariants + remaining phases** (using the compact tables and header sketches above).
- **Tag Preparatory Refactorings & Orthogonal Prerequisites as `` `[STANDALONE-PREREQ]` ``:** Whenever a roadmap requires immediately unblocked enabling work in an existing subsystem (e.g., `DataManagerIO` loader/saver columns, `TransformsV2` algorithms, `MLCore` command routing, or `std::expected` error-handling cleanups) that has **zero dependency on the epic's unfinished core infrastructure**, mark its heading or bullet with the exact searchable literal `` `[STANDALONE-PREREQ]` `` (`grep -rn "\[STANDALONE-PREREQ\]" docs/`). Once a `[STANDALONE-PREREQ]` item merges with its own unit tests, **delete its spec block from the active roadmap immediately** (leaving at most a 1-line link to the owning module's `.qmd` doc) so core roadmaps shrink continuously.
- **One Transformation Per Modular Sub-Step & Commit:** Whenever a phase requires new `TransformsV2` transformations, run `python3 tools/static_analysis/list_transforms.py --include-headers` first to reuse existing transforms, and **never** lump multiple new transformations into one checklist bullet or shared header. Give each genuinely new transformation its own dedicated sub-step (`src/TransformsV2/algorithms/<TransformName>/<TransformName>.{hpp,cpp,test.cpp}`) intended as a single self-contained commit.
- Archive completed phase receipts and historical bug logs into a companion `*_completed.md` file or the module's canonical `docs/developer/<Module>/*.qmd` reference page.

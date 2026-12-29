# `TensorDesign` v2 Refactor Roadmap: Entity Rows & Unified `TransformsV2` Column Pipelines (`[STANDALONE-PREREQ]`)

> **Status:** Active — **Phase 1 (`1.0` & `1a–1h` + Gate 1) Complete** (archived in [`tensor_design_v2_refactor_completed.md`](tensor_design_v2_refactor_completed.md)); **Phases 1.5–4 Active** (`[STANDALONE-PREREQ]` superseding [`tensor_design_hardening_and_fuzzing_roadmap.md`](tensor_design_hardening_and_fuzzing_roadmap.md) ahead of [`Entity Phase 6`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation) and [`Diagnostics Levels 1.6–5`](../architecture/uncertainty_and_diagnostics_roadmap.md#3-cumulative-implementation-plan-levels-15)).  
> **Core Thesis:** **Rows are produced by one unified Row DAG (`Root -> optional Row TransformPipeline`, emitting `RowDescriptor::EntityId`, `TimeFrameIndex`, or `Ordinal`), and every `ColumnSpec` is ONE type-checked `TransformsV2` `TransformPipeline` (`RowInputDescriptor -> ... -> float | TensorData [N, K]`).**  
> **Completed Diary & Shipped Phase 1 Signatures:** [`tensor_design_v2_refactor_completed.md`](tensor_design_v2_refactor_completed.md)  
> **Related Docs:** [`TensorDesignBuilder` (`TensorDesignBuilder.qmd`)](TensorDesignBuilder.qmd) · [`TensorColumnBuilders` (`../transforms_v2/TensorColumnBuilders.qmd`)](../transforms_v2/TensorColumnBuilders.qmd) · [Entity & Lineage v2 Roadmap (`../Entity/entity_lineage_v2_roadmap.md`)](../Entity/entity_lineage_v2_roadmap.md) · [`ShadowOracle` v2 Roadmap (`../Entity/shadow_oracle_v2_roadmap.md`)](../Entity/shadow_oracle_v2_roadmap.md) · [Uncertainty & Diagnostics Roadmap (`../architecture/uncertainty_and_diagnostics_roadmap.md`)](../architecture/uncertainty_and_diagnostics_roadmap.md) · [Workspace JSON Config Loading Roadmap (`../DataManager/IO/json_config_loading_refactor_roadmap.md`)](../DataManager/IO/json_config_loading_refactor_roadmap.md)

---

## 1. Motivation & v2 Architecture Overview

`TensorDesign` v1 predated `EntityRegistry`, `RowDescriptor::EntityId`, `ProvenanceDag` (`OpNode`), physical `ClockTicks` container queries, and `OverlayPayloadProvider`. As a result, v1 accumulated five `RowType`s (`Interval`, `Timestamp`, `DerivedFromSource`, `TimeFrame`, `Ordinal`), three nested string-encoded mini-DAGs per column (`pipeline_json`, `row_pipeline_json`, `pipeline_value_bindings[].source_pipeline_json`, plus `interval_property`), a parallel UI composition type system (`IRowModifier`, `EffectiveRowType`, `AggregatorCompositionRules`), and a ~270-line duplicate evaluator in [`CompiledShadowDag.cpp`](../../../src/Diagnostics/ShadowDag/CompiledShadowDag.cpp) that rejected `row_pipeline_json` and `pipeline_value_bindings`.

### The `TensorDesign` v2 Simplification

1. **One Unified Row DAG (`RowSourceSpec -> optional row_pipeline`) Spanning Three Crisp `RowDescriptor` Roles:**
   - **Entity Rows (`RowDescriptor::EntityId`):** Produced when the Row DAG starts from a bound **`EntityContainer`** (`DigitalIntervalSeries`, `DigitalEventSeries`, `MaskData`, `LineData`, `PointData`) or homogeneous **`EntityGroup`** (discrete element subset *or* `ContainerCohort` of `ContainerEntity`s such as 400 sorted units) with an identity (`0`-step) or `BitmaskSurvivor1To1` filtering `row_pipeline`. Every row retains its bound `EntityId` (`8 B/row`) + parallel SoA `edit_version` (`4 B/row`) for dirty-row caching, `EntityGroup` / `ConditionFactor` comparisons, `MLCore` (`filterRows`), `ScatterPlotWidget`, and Parquet export.
   - **Clock-Grid Signal Rows (`RowDescriptor::TimeFrameIndex`):** Produced from a **`ClockGrid`** (`TimeFrame` `time_key` via `16 B` `DenseTimeIndexStorage`, or an `AnalogTimeSeries` `TimeIndexStorage`), avoiding `20 MB` `TimeEntity` slot allocations on million-sample signal matrices feeding `TensorCAR`, `TensorWhitening`, `TensorCentralDifference`, and `TensorToAnalog`.
   - **Ordinal Derived / Unbound Rows (`RowDescriptor::Ordinal`):** Produced automatically whenever `row_pipeline` synthesizes derived sub-items without 1:1 session `EntityId` retention or runs over unbound shadow containers in `CompiledShadowDag` (`EntityId == 0`, variable $N^{(k)}$ per draw).
2. **Every `ColumnSpec` Is ONE `TransformPipeline` Terminating at `float` (`[N, 1]`) OR `TensorData` (`[N, K]`):**
   - Validated statically via `TypeChainResolver::resolveRowPipelineTypeChain` / `rowPipelineProducesColumnBlock` *(shipped in Phase 1h)* starting from `RowInputDescriptor`.
   - Multiple `ColumnSpec` blocks concatenate horizontally along Axis 1 (`[N, K_1 + K_2 + ...]`); when `columns.size() == 1` and outputs `TensorData`, that `[N, K]` `TensorData` is returned directly with zero concatenation copy.
   - Cross-container slicing (`FilterInInterval`, all 7 `ClockTicksViewableContainer` types) and analog instant-sampling (`SampleAtTick`, `AnalogTimeSeries -> float`) resolve external payloads by compiled `ContainerEntity` `EntityId` via `ComputeContext::payload_provider` (`IPayloadProvider const *`), while 1-tick slices `[t, t]` of discrete/ragged containers compose `TickToInterval(0, 0) -> FilterInInterval`.
3. **Batched `GatherResult<X>` Memoization:**
   - Ephemeral trial slices remain unbound (`0` `EntityRegistry` locks/allocations): `CompiledTensorDesignPlan` batches per-row slices via `GatherResult<X>::createFromClockTicksWindows` *(shipped in Phase 1a/1h)* and shares zero-copy views across sibling `ColumnSpec`s that slice the same `(window_geometry, source_id)`.

```mermaid
flowchart LR
    subgraph Upstream["Workspace ProvenanceDag (TransformsV2 OpNodes)"]
        U1["Whole-Container & Row-Filtering Steps\n(AnalogFilter, AdjustDigitalIntervals,\nMaskArea, AnalogIntervalThreshold)"]
    end

    subgraph TD2["TensorDesign v2 (CompiledTensorDesignPlan)"]
        RS["1. RowSourceSpec (+ optional row_pipeline)\n• EntityContainer / EntityGroup -> RowDescriptor::EntityId\n• Synthesized / Unbound Row DAG -> RowDescriptor::Ordinal\n• ClockGrid -> RowDescriptor::TimeFrameIndex"]
        CP["2. ColumnSpec = ONE TransformPipeline\nRowInputDescriptor -> [Geometry Steps] ->\n[FilterInInterval / SampleAtTick] ->\n[Sub-DataObject Steps] -> float | TensorData [N, K]"]
        EX["3. Vectorized Execution Shapes\n• Pure Element: 512-elem L1 batch (0 views)\n• Instant Sample: bulk ClockTicks / same-clock scan\n• Sub-DataObject Slice: memoized GatherResult<X>"]
        RS --> CP --> EX
    end

    subgraph Consumers["Consumers & Dual-Engine Fuzzing"]
        LIVE["LazyColumnTensorStorage +\nTensorColumnInvalidation"]
        DAG["Diagnostics::CompiledShadowDag\n(Deletes ~270-LOC duplicate evaluator)"]
        FUZZ["Google FuzzTest +\nShadowOracle v2 (32/32 cmds, Laws M1 & M2)"]
    end

    U1 --> RS
    EX --> LIVE
    EX --> DAG
    EX --> FUZZ
```

---

## 2. Remaining Architectural Design (Parnas + LLVM + Google)

*(Completed Phase 1 primitives in `Entity`, `GatherResult`, and `TransformsV2` (`IntervalToTick`, `TickToInterval`, `IntervalMetric`, `EntityTimestamp`, `FilterInInterval`, `SampleAtTick`, 7-container `GatherPipelineExecutor`, and `RowInputDescriptor` `TypeChainResolver`) are documented in [`tensor_design_v2_refactor_completed.md`](tensor_design_v2_refactor_completed.md).)*

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)

* **Owning Modules & Tiers for Remaining Phases (`1.5–4`):**
  * **`TransformsV2` (`Tier 2` — `src/TransformsV2/`):**
    * Promotes `PointCoordinate` (`algorithms/PointCoordinate/`) from a manual `PointData -> RaggedAnalogTimeSeries` container transform to a pure `Point2D<float> -> float` element transform (retaining `PointData -> RaggedAnalogTimeSeries` automatically via `TransformPipeline::execute<PointData>` L1-batched lifting while unlocking `PointEntity` rows, `CalculateMaskCentroid -> PointCoordinate`, and `ExtractLinePoint -> PointCoordinate`).
    * Adds `FirstValue` (`span<TimeValuePoint> -> float`) and `FirstValueRaw` (`span<float> -> float`) to `ValueRangeReductions` (`quiet_NaN` on empty span) for 1-tick `[t, t]` ragged/point slice reductions.
    * Splits pure `PipelineDescriptor` DTO structs out of `TransformsV2/io/PipelineLoader.hpp` into lightweight `TransformsV2/io/PipelineDescriptor.hpp` (re-exported by `PipelineLoader.hpp`) so `TensorDesignSpec.hpp` avoids pulling `TransformPipeline.hpp` and `<fstream>` into downstream translation units.
  * **`DataManager` (`Tier 2` — `src/DataManager/utils/DerivedTimeFrame.cpp`):**
    * Enforces non-decreasing `ClockTicks` in `createDerivedTimeFrame` so overlapping `DigitalIntervalSeries` with `IntervalEdge::END` cannot construct non-monotonic `TimeFrame`s that violate binary-search preconditions.
  * **`TensorDesign` (`Tier 2` — `src/TensorDesign/`):**
    * Owns `RowSourceSpec` (`EntityContainer`, `EntityGroup`, `ClockGrid` + optional nested `row_pipeline`), 2-field `ColumnSpec` (`{ name, pipeline }`), and `CompiledTensorDesignPlan` (`buildLazy`, `rebuildLazy`, `evaluateMaterialized`, `compileFromSpec`, `compileFromOpNode`).
    * Stores **only `EntityId`s (`RowDescriptor::EntityId`, `8 B/row`) + parallel SoA `std::vector<std::uint32_t> row_edit_versions` (`4 B/row`)** on entity-backed row axes, powering the **3-level exact cache**:
      1. *Level 1 — Container & clock `VersionedEntityId` short-circuit ($O(1)$)*: instant column hit when upstream container/clock revisions match.
      2. *Level 2 — Dirty-row partial recompute ($O(N)$ single-lock version compare via `EntityRegistry::resolveBatchEditVersions`, $O(\Delta N)$ compute)*: tombstoned rows (`version == 0`) write `quiet_NaN`, unchanged rows reuse cached floats, and only version-bumped rows re-evaluate.
      3. *Level 3 — Incremental table rebuild (`rebuildLazy`, $O(\Delta N)$)*: carries over cached floats for all surviving `(EntityId, edit_version)` rows whose external `VersionedEntityId`s match.
    * Subscribes `TensorColumnInvalidation` (`LazyInvalidationRelay`) to each column's external slice/sample `ContainerEntity` IDs plus the distinct owning `ContainerEntity` IDs of the row axis whenever `$row` is dereferenced (**never** `EntityGroupManager::getGroupObservers()`, so interactively re-grouping rows for condition comparisons causes `0` cache flushes).
    * Commits `"TensorDesign"` `OpNode`s (`slot 0` = row source with `mapping_input_slot = 0U`; `slots 1..M` = deduplicated external data containers or `ContainerCohort` member edges; unioned `max`-envelope `CouplingStencil`) and registers `"BuildTensorDesign"` in `commands::registerCommandSubPayloadValidator`.
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/ShadowDag/CompiledShadowDag.cpp`):**
    * Routes `"TensorDesign"` `OpNode` compilation and `OverlayPayloadProvider` replay through `CompiledTensorDesignPlan::compileFromOpNode` + `evaluateMaterialized`, deleting its ~270-line duplicate evaluator.
  * **`DataViews` (`Tier 3` — `src/WhiskerToolbox/DataInspector_Widget/TensorData/`):**
    * `TensorDesigner` and `ColumnConfigDialog` configure `RowSourceSpec` (`EntityContainer`, `EntityGroup`, `ClockGrid`) and edit one type-checked `PipelineDescriptor` per column driven by `CompiledTensorDesignPlan::rowInputDescriptor` + `resolveRowPipelineTypeChain`, replacing legacy `convert_data_type_to_string` with `dataTypeClassName` / `dataTypeDisplayName`.
  * **Test & Fuzz Harnesses (`Test` — `tests/shared/stochastic/`, `tests/fuzz/integration/TensorDesign/`, `tests/Entity/oracle_v2/`):**
    * `TensorDesignFuzzFixtures` drives both Google `FuzzTest` (`fuzz_tensor_design_registry`) and `ShadowOracle` v2 (`BuildTensorDesign` `32 / 32` commands + `verifyTensorDesignMetamorphicLineage` for `Laws M1 & M2`).
* **Non-Goals / Forbidden Knowledge:**
  * **Zero edits** to `Tier 0` (`ParameterSchema`, `TimeFrame`, `DataTypeEnum`, `DataTypeTraits`) or `TensorData` / `RowDescriptor` (`Tier 1`); **`0 B`** per-element SoA payload or `EntitySlot` size delta.
  * **Zero test/fuzz hooks, flags, or contract structs** in `src/` (Mandatory Stop-Rule #1).
  * `TransformsV2` remains `100%` unaware of `TensorDesign`, `Diagnostics`, and Qt; `TensorDesign` remains `100%` unaware of `Diagnostics`, `JsonPipeline`, and Qt.

---

### 2. Remaining Layering, Build-Graph, & Clean-Deletion Delta Table (LLVM)

| CMake Target | Tier | Public `.hpp` Surface Added / Modified | Deleted / Retired Surface | `target_link_libraries` Delta |
| :--- | :---: | :--- | :--- | :--- |
| `Tier 0` & `Tier 1` (`Entity`, `DataObjects`) | `0–1` | `None` *(Phase 1.0 `resolveBatchEditVersions` already shipped)* | `None` | `None` |
| `DataManager` | `Tier 2` | `None` (internal monotonic `ClockTicks` guard in `utils/DerivedTimeFrame.cpp`) | `None` | `None` |
| `TransformsV2` | `Tier 2` | **NEW:** `io/PipelineDescriptor.hpp` (lightweight DTO header split from `PipelineLoader.hpp`, `#include <rfl/Generic.hpp>` + STL only)<br>**MODIFY:** `algorithms/PointCoordinate/PointCoordinate.hpp` (`Point2D<float> -> float` element transform), `algorithms/RangeReductions/ValueRangeReductions.hpp` (`firstValue`, `firstValueRaw`) | **DELETE (Phase 3b):** `extension/gatherResult/RowGatherGeometry.{hpp,cpp}`, `ColumnRecipe::row_pipeline_json`, `ColumnRecipe::pipeline_value_bindings`, `PipelineValueBindingRecipe`, `ColumnRecipe::interval_property`, `IntervalProperty`, `buildIntervalPropertyProvider` | `None` |
| `TensorDesign` | `Tier 2` | **NEW:** `CompiledTensorDesignPlan.hpp`<br>**MODIFY:** `TensorDesignSpec.hpp` (`RowSourceKind`, `RowSourceSpec`, `ColumnSpec`, `#include "TransformsV2/io/PipelineDescriptor.hpp"`), `TensorDesignBuilder.{hpp,cpp}`, `DesignPresetRegistry.{hpp,cpp}`, `ColumnRecipePresetRegistry.{hpp,cpp}`, `Presets/BuiltInPresets.{hpp,cpp}`, `register_tensordesign_commands.cpp` (`registerCommandSubPayloadValidator`) | **DELETE (Phase 3b):** `RowType` (`DerivedFromSource`, `Ordinal`, etc.), `IRowModifier`, `RowModifierRegistry`, `EffectiveRowType`, `AggregatorCompositionRules`, `ColumnOutputKind`, `GatheredOutputType` | `None` (`0` `JsonPipeline` link) |
| `Diagnostics` | `Tier 2` | `None` (`ShadowDag/CompiledShadowDag.cpp` delegates `"TensorDesign"` `OpNode`s to `CompiledTensorDesignPlan`) | **DELETE (Phase 2b):** ~270-line private `CompiledTensorDesignNode` / `extractRowAxisFromPayload` / `sampleFloatSeriesAtRowTimes` duplicate engine | `None` |
| `DataViews` (`TensorDesigner`) | `Tier 3` | **MODIFY:** `TensorDesigner.{hpp,cpp}`, `ColumnConfigDialog.{hpp,cpp}` (3-mode `RowSourceSpec` selector + single type-checked `ColumnSpec` pipeline editor) | **DELETE (Phase 3a):** `DesignerRowType` 5-mode enum, row-modifier combo/stitcher, `interval_property` group, and `pipeline_value_bindings` dialog plumbing | `None` |
| `fuzz_tensor_design_registry` & `test_entity_state_machine` | `Test` | **NEW:** `tests/shared/stochastic/TensorDesignFuzzFixtures.hpp`, `tests/Entity/oracle_v2/TensorDesignFuzzCoverage.test.cpp`<br>**MODIFY:** `CommandFuzzCatalog.hpp`, `ScratchPipelineSynthesizer.hpp`, `MetamorphicLineageVerifier.hpp` | Retire obsolete static 10-pair `FuzzScalarPresetComposition` stub | `None` |

---

### 3. Literal C++ Header Sketches for Remaining Phases (Google)

```cpp
// MODIFY: src/TransformsV2/algorithms/PointCoordinate/PointCoordinate.hpp (Phase 1i)
// Promoted from PointData -> RaggedAnalogTimeSeries container transform to pure Point2D<float> -> float
// element transform (automatic L1-batched container lifting preserves PointData -> RaggedAnalogTimeSeries).
namespace Neuralyzer::Transforms::V2::Examples {

enum class PointCoordinateComponent { X, Y };

struct PointCoordinateParams {
    PointCoordinateComponent coordinate{PointCoordinateComponent::X};
};

[[nodiscard]] float pointCoordinate(
        Point2D<float> const & point,
        PointCoordinateParams const & params);

} // namespace Neuralyzer::Transforms::V2::Examples


// NEW: src/TransformsV2/io/PipelineDescriptor.hpp (Phase 1k)
// Pure reflect-cpp DTO structs extracted from PipelineLoader.hpp (no TransformPipeline.hpp or <fstream>)
// so TensorDesignSpec.hpp stays lightweight across Tier-2 and Tier-3 translation units.
namespace Neuralyzer::Transforms::V2::Examples {
struct PipelineMetadata { /* existing fields */ };
struct PipelineStepDescriptor { /* existing fields */ };
struct PreReductionStepDescriptor { /* existing fields */ };
struct RangeReductionStepDescriptor { /* existing fields */ };
struct PipelineDescriptor {
    std::optional<PipelineMetadata> metadata;
    std::optional<std::vector<PreReductionStepDescriptor>> pre_reductions;
    std::vector<PipelineStepDescriptor> steps;
    std::optional<RangeReductionStepDescriptor> range_reduction;
};
} // namespace Neuralyzer::Transforms::V2::Examples


// MODIFY: src/TensorDesign/TensorDesignSpec.hpp (Phase 2a/2b)
// Unified Row DAG (Root -> optional nested row_pipeline) + 1-pipeline ColumnSpec (-> float | TensorData [N, K]).
#ifndef TENSOR_DESIGN_SPEC_HPP
#define TENSOR_DESIGN_SPEC_HPP

#include "Entity/EntityTypes.hpp"
#include "TransformsV2/io/PipelineDescriptor.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Neuralyzer::TensorDesign {

enum class RowSourceKind : std::uint8_t {
    None = 0,
    EntityContainer = 1, ///< Discrete container -> EntityId (or Ordinal when row_pipeline synthesizes sub-items / unbound)
    EntityGroup = 2,     ///< Homogeneous EntityGroup (element subset OR ContainerCohort) -> EntityId
    ClockGrid = 3        ///< TimeFrame (time_key) or AnalogTimeSeries grid (data_key) -> TimeFrameIndex
};

struct RowSourceSpec {
    RowSourceKind kind = RowSourceKind::None;
    std::string data_key;          ///< Active for EntityContainer or Analog-backed ClockGrid
    std::string time_key;          ///< Active for TimeFrame-backed ClockGrid
    GroupId group_id{0};           ///< Active for EntityGroup
    /// Optional table-wide Row TransformPipeline as a nested JSON object (e.g. AdjustDigitalIntervals)
    std::optional<Transforms::V2::Examples::PipelineDescriptor> row_pipeline{};
};

struct ColumnSpec {
    std::string name;              ///< Column name (for -> float) or prefix/block label (for -> TensorData [N, K])
    /// Single nested PipelineDescriptor JSON object: RowInputDescriptor -> ... -> float | TensorData [N, K]
    Transforms::V2::Examples::PipelineDescriptor pipeline{};
};

struct TensorDesignSpec {
    std::string tensor_key;
    std::string output_time_key = "default";
    RowSourceSpec row_source;
    std::vector<ColumnSpec> columns;
};

} // namespace Neuralyzer::TensorDesign

#endif // TENSOR_DESIGN_SPEC_HPP


// NEW: src/TensorDesign/CompiledTensorDesignPlan.hpp (Phase 2a)
// Single canonical IPayloadProvider-backed compiler/evaluator shared by TensorDesignBuilder (lazy)
// and Diagnostics::CompiledShadowDag / MetamorphicLineageVerifier (materialized counterfactuals).
#ifndef NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP
#define NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP

#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "TransformsV2/core/PipelineError.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"

#include <expected>
#include <memory>
#include <vector>

class DataManager;
class EntityGroupManager;
class EntityRegistry;
class IPayloadProvider;
class TensorData;

namespace Neuralyzer::TensorDesign {

struct ResolvedTensorDesignProvenance {
    std::vector<Entity::Lineage::OpInputEdge> input_edges;
    std::vector<std::vector<EntityId>> per_column_observed_entities;
    Entity::Lineage::MappingDescriptor row_mapping{Entity::Lineage::PiecewiseRunMap{}};
    Entity::Lineage::CouplingStencil composed_stencil{Entity::Lineage::PointwiseCoupling{}};
    std::uint16_t mapping_input_slot = 0U; ///< Always slot 0 (never kAllElementInputSlots)
};

class CompiledTensorDesignPlan {
public:
    [[nodiscard]] static std::expected<CompiledTensorDesignPlan, Transforms::V2::PipelineError>
    compileFromSpec(DataManager const & dm, TensorDesignSpec const & spec);

    [[nodiscard]] static std::expected<CompiledTensorDesignPlan, Transforms::V2::PipelineError>
    compileFromOpNode(
            Entity::Lineage::OpNode const & op,
            IPayloadProvider const & base_payloads,
            EntityRegistry const & registry,
            EntityGroupManager const * groups = nullptr);

    [[nodiscard]] Transforms::V2::RowInputDescriptor rowInputDescriptor() const noexcept;

    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    buildLazy(
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            DataManager * dm_for_observers = nullptr) const;

    [[nodiscard]] std::expected<TensorData, Transforms::V2::PipelineError>
    rebuildLazy(
            IPayloadProvider const & payloads,
            EntityRegistry const & registry,
            TensorData const & previous_tensor,
            Entity::Lineage::OpNode const & previous_op,
            DataManager * dm_for_observers = nullptr) const;

    [[nodiscard]] std::expected<std::shared_ptr<TensorData>, Transforms::V2::PipelineError>
    evaluateMaterialized(
            IPayloadProvider const & payloads,
            EntityRegistry const & registry) const;

    [[nodiscard]] ResolvedTensorDesignProvenance const & provenance() const noexcept;

private:
    struct Impl;
    std::shared_ptr<Impl const> _impl;
};

} // namespace Neuralyzer::TensorDesign

#endif // NEURALYZER_TENSORDESIGN_COMPILED_TENSOR_DESIGN_PLAN_HPP


// NEW: tests/shared/stochastic/TensorDesignFuzzFixtures.hpp (Phase 4a)
// Shared stochastic generator & invariant oracle for Google FuzzTest and ShadowOracle v2.
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_TENSOR_DESIGN_FUZZ_FIXTURES_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_TENSOR_DESIGN_FUZZ_FIXTURES_HPP

#include "TensorDesign/TensorDesignSpec.hpp"
#include "stochastic/PipelineFuzzFixtures.hpp"
#include "stochastic/StochasticDataBuilders.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

class DataManager;
class TensorData;

namespace Neuralyzer::TestStochastic {

struct FuzzColumnPipelineSpec {
    std::uint8_t geometry_selector = 0;   ///< Direct T_row, EntityTimestamp, IntervalToTick, TickToInterval, IntervalMetric
    std::uint8_t projection_selector = 0; ///< None (pure element/cohort), FilterInInterval, SampleAtTick
    std::uint8_t target_slot_selector = 0;
    std::int16_t window_pre = 0;
    std::int16_t window_post = 0;
    bool allow_type_mismatch = false;     ///< Controlled negative fuzzing of TypeChainResolver rejections
    std::vector<FuzzStepSpec> post_slice_steps;
    std::uint16_t reduction_selector = 0;
};

struct FuzzTensorDesignWorkspaceSpec {
    std::uint8_t primary_clock_mode = 0;
    std::uint8_t secondary_clock_mode = 3;
    std::vector<FuzzContainerSpec> containers;
};

struct FuzzTensorDesignInput {
    std::uint8_t row_kind_selector = 0;   ///< EntityContainer (all 5 discrete types), EntityGroup, ClockGrid, + negative None
    std::uint8_t row_source_selector = 0;
    bool explicit_output_time_key = false;
    std::vector<FuzzColumnPipelineSpec> columns;
};

void populateFuzzTensorDesignWorkspace(DataManager & dm, FuzzTensorDesignWorkspaceSpec const & ws_spec);
[[nodiscard]] TensorDesign::TensorDesignSpec decodeFuzzTensorDesignSpec(DataManager & dm, FuzzTensorDesignInput const & input);
[[nodiscard]] std::vector<std::tuple<std::string, FuzzTensorDesignWorkspaceSpec>> collectTensorDesignJsonSeeds();
[[nodiscard]] std::optional<std::string> verifyDesignedTensorInvariants(
        DataManager & dm,
        TensorDesign::TensorDesignSpec const & spec,
        TensorData & lazy_tensor);

} // namespace Neuralyzer::TestStochastic

#endif // NEURALYZER_TESTS_SHARED_STOCHASTIC_TENSOR_DESIGN_FUZZ_FIXTURES_HPP
```

---

### 4. Key Design Decisions & Alternatives Considered

1. **`RowDescriptor::EntityId` Whenever a Row Has an `EntityId`:** Emit `RowDescriptor::EntityId` for every bound discrete container (`DigitalIntervalSeries`, `DigitalEventSeries`, `MaskData`, `LineData`, `PointData`) and `EntityGroup` whose Row DAG preserves 1-to-1 entity identity (identity or `BitmaskSurvivor1To1` filtering). Omit `EntityId` **only** when no `EntityId` exists: `ClockGrid` sample axes (`RowDescriptor::TimeFrameIndex` via `16 B` `DenseTimeIndexStorage`) and synthesized/unbound rows (`RowDescriptor::Ordinal`).
2. **Ephemeral Trial-Slice Views vs. Persistent `ContainerCohort` Rows:** Persistent containers in an `EntityGroup` (`ContainerCohort`) use their existing `ContainerEntity` `EntityId`s as rows, whereas ephemeral per-trial sub-container views sliced by `FilterInInterval` remain unbound (`EntityId{0}`), zero-copy `GatherResult<X>` views (`0` `EntityRegistry` locks across $K = 1{,}000$ shadow draws).
3. **Owner-Container Observer Wiring (Not `EntityGroupManager::getGroupObservers()`):** A built `TensorData`'s row axis is snapshotted at build time (`num_rows = N`), so interactively re-grouping rows for condition comparisons must **not** flush lazy column caches. Columns on `EntityGroup` tables subscribe `TensorColumnInvalidation` to the distinct owning `ContainerEntity` IDs of the snapshotted row entities (when `$row` is dereferenced) plus any external `FilterInInterval` / `SampleAtTick` target `ContainerEntity` IDs.
4. **Clean v2 JSON Schema Cut & Nested `PipelineDescriptor` Objects:** `ColumnSpec::pipeline` and optional `RowSourceSpec::row_pipeline` serialize directly as nested `PipelineDescriptor` JSON objects via `reflect-cpp` (supporting `Commands` `--var` substitution), with zero legacy v1 JSON translation shim once v1 plumbing is deleted in Phase 3b.

---

## 3. Supported Row Domains & Canonical Scenarios

### Supported Row Domains & Single-Pipeline Column Chains

| `RowSourceSpec` | Row `T_row` (`std::type_index`) | `RowDescriptor` | Example Single-Pipeline Column (`pipeline`) | Execution Shape |
| :--- | :--- | :--- | :--- | :--- |
| `EntityContainer("masks")` | `Mask2D` | `EntityId` (`MaskEntity`) | `MaskSkeletonize -> MaskToLine -> CalculateLineLength` | 512-elem L1 batch (`0` views) |
| `EntityContainer("whiskers")` | `Line2D` | `EntityId` (`LineEntity`) | `CalculateLineCurvature` (`position = 0.5`) | 512-elem L1 batch (`0` views) |
| `EntityContainer("keypoints")` | `Point2D<float>` | `EntityId` (`PointEntity`) | `PointCoordinate` (`coordinate = "X"`) | 512-elem L1 batch (`0` views) *(Phase 1i)* |
| `EntityContainer("contacts")` | `ClockTicksInterval` | `EntityId` (`IntervalEntity`) | `IntervalMetric(DurationTicks)` | 512-elem L1 batch (`0` views) |
| `EntityContainer("contacts")` | `ClockTicksInterval` | `EntityId` (`IntervalEntity`) | `FilterInInterval("curvature") -> RangeReduction("MeanValue")` | Memoized `GatherResult<Analog>` |
| `EntityContainer("contacts")` | `ClockTicksInterval` | `EntityId` (`IntervalEntity`) | `FilterInInterval("masks") -> CalculateMaskArea -> RangeReduction("MaxValue")` | Memoized `GatherResult<MaskData>` |
| `EntityContainer("contacts")` | `ClockTicksInterval` | `EntityId` (`IntervalEntity`) | `IntervalToTick(Start) -> SampleAtTick("angle")` | Bulk `ClockTicks` sample (`0` views) |
| `EntityContainer("whiskers")` | `Line2D` | `EntityId` (`LineEntity`) | `EntityTimestamp -> SampleAtTick("lfp")` | Bulk `ClockTicks` sample (`0` views) |
| `EntityContainer("contacts")` | `ClockTicksInterval` | `EntityId` (`IntervalEntity`) | `IntervalToTick(Start) -> TickToInterval(pre=0, post=0) -> FilterInInterval("nose_kp") -> PointCoordinate("X") -> RangeReduction("FirstValue")` | 1-tick `GatherResult<PointData>` view *(Phases 1i–1j)* |
| `EntityContainer("contacts")` | `ClockTicksInterval` | `EntityId` (`IntervalEntity`) | `IntervalToTick(Start) -> TickToInterval(pre=50, post=150) -> FilterInInterval("spikes") -> RangeReduction("EventCount")` | Memoized `GatherResult<Event>` *(preserves pre-onset `[-50, 0)` spikes)* |
| `EntityContainer("stimuli")` | `ClockTicks` | `EntityId` (`EventEntity`) | `TickToInterval(pre=100, post=200) -> FilterInInterval("lfp") -> RangeReduction("MaxValue")` | `GatherResult<Analog>` on event rows |
| `EntityGroup(cohort_400_units)` | `DigitalEventSeries` | `EntityId` (`ContainerEntity`) | `RangeReduction("EventCount")` | Direct per-unit container evaluation |
| `ClockGrid(time_key="camera")` | `ClockTicks` | `TimeFrameIndex` (`16 B` dense) | `SampleAtTick("lfp")` | $O(N)$ same-clock copy or bulk `ClockTicks` scan |

---

### Scenario 1: Multi-Line `LineData` Features (`LineEntity` Rows + Dirty-Row `edit_version` Cache)

`"whiskers"` (`LineData` on `"camera"`) holds `5` tracked lines across `2` frames (`[e_101, e_102, e_103]` at frame `10`; `[e_104, e_105]` at frame `11`). Every entity-backed table shares the same lightweight `FrozenEntityRowAxis` (`8 B` `EntityId` + `4 B` `edit_version` per row, `0` payload copies):

```cpp
struct FrozenEntityRowAxis {
    VersionedEntityId row_container_vid;                     // {containerId("whiskers"), whiskers->version()} (0 for multi-container group)
    VersionedEntityId row_clock_vid;                         // {clockId("camera"), camera_tf_version}
    EntityKind row_entity_kind;                              // EntityKind::LineEntity
    std::shared_ptr<std::vector<EntityId> const> entity_ids; // [e_101..e_105] (N = 5)
    std::vector<std::uint32_t> build_edit_versions;          // Queried in 1 lock via EntityRegistry::resolveBatchEditVersions
    RowDescriptor row_descriptor;                            // RowDescriptor::fromEntityIds(entity_ids, camera_tf)
    bool is_full_single_container = true;
};
```

```json
{
  "tensor_key": "whisker_line_features",
  "row_source": { "kind": "EntityContainer", "data_key": "whiskers" },
  "columns": [
    {
      "name": "length",
      "pipeline": {
        "steps": [{ "step_id": "len", "transform_name": "CalculateLineLength", "parameters": {} }]
      }
    },
    {
      "name": "distal_curvature",
      "pipeline": {
        "steps": [
          { "step_id": "tip", "transform_name": "ExtractLineSubsegment", "parameters": { "start_position": 0.7, "end_position": 1.0 } },
          { "step_id": "curv", "transform_name": "CalculateLineCurvature", "parameters": { "position": 0.5 } }
        ]
      }
    }
  ]
}
```

- **Initial evaluation:** When `is_full_single_container && live_vid == row_container_vid`, evaluates `line_data->owningDataSpan()` in contiguous `512`-element L1 chunks (`0` `EntityId` lookups, `0` intermediate `RaggedAnalogTimeSeries` allocations).
- **Post-edit lazy re-evaluation:** If `live_vid != cached_container_vid`, `registry.resolveBatchEditVersions(*rows.entity_ids, live_versions)` diffs row versions under **1 mutex lock**—tombstoned rows (`0`) write `quiet_NaN`, unchanged rows keep their cached `float`, and only dirty rows dereference `getDataByEntityId` into a `512`-element batch.

---

### Scenario 2: Cross-Clock Overlapping Trial Spike Counts (`Start ± 300`, `End ± 300`, `End + 30000 ± 300` `ClockTicks`)

`"trials"` (`DigitalIntervalSeries` on `30 Hz` `"camera"`, `1` frame = `1,000` `ClockTicks`) has overlapping intervals `e_201 = [10'000, 90'000]` and `e_202 = [20'000, 40'000]`; `"spikes"` (`DigitalEventSeries` on `30 kHz` `"ephys"`) is sliced around three anchors:

```json
{
  "tensor_key": "trial_anchor_spike_counts",
  "row_source": { "kind": "EntityContainer", "data_key": "trials" },
  "columns": [
    {
      "name": "spikes_start_pm300",
      "pipeline": {
        "steps": [
          { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "Start", "offset": 0 } },
          { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } },
          { "step_id": "slice",  "transform_name": "FilterInInterval", "parameters": { "source_key": "spikes" } }
        ],
        "range_reduction": { "reduction_name": "EventCount" }
      }
    },
    {
      "name": "spikes_end_pm300",
      "pipeline": {
        "steps": [
          { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "End", "offset": 0 } },
          { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } },
          { "step_id": "slice",  "transform_name": "FilterInInterval", "parameters": { "source_key": "spikes" } }
        ],
        "range_reduction": { "reduction_name": "EventCount" }
      }
    },
    {
      "name": "spikes_post_end_30k_pm300",
      "pipeline": {
        "steps": [
          { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "End", "offset": 30000 } },
          { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } },
          { "step_id": "slice",  "transform_name": "FilterInInterval", "parameters": { "source_key": "spikes" } }
        ],
        "range_reduction": { "reduction_name": "EventCount" }
      }
    }
  ]
}
```

- `CompiledTensorDesignPlan` splits each column at `FilterInInterval("spikes")` into its element geometry prefix (`ClockTicksInterval -> ClockTicksInterval`) and post-slice suffix (`DigitalEventSeries -> EventCount -> float`), evaluating dirty row windows via `GatherResult<DigitalEventSeries>::createFromClockTicksWindows` so Row `0` (`[89'700, 90'300]`) and Row `1` (`[39'700, 40'300]`) are **never** re-sorted by `.start` and `±300` sub-frame `ClockTicks` offsets are **never** quantized onto `"camera"`.

---

### Scenario 3: Condition-Grouped Row Partitioning & `[N, K]` `TensorData` Column Blocks

- **`EntityGroup` / `ConditionFactor` Partitioning (`0` Rebuilds):** Because Scenario 2 emits `RowDescriptor::EntityId` (`[e_201, e_202]`), downstream consumers (`MLCore` `LabelSourceEntityGroups`, `ScatterPlotWidget`, summary tools) partition `tensor.rows().entityIds()` via `groups.getEntityFactorLevel(factor_id, row_ids[r])` in $O(N)$ with zero tensor rebuilds or cache invalidations when trials are re-grouped.
- **Multi-Column `TensorData [N, K]` Column Blocks:** Because `rowPipelineProducesColumnBlock` accepts terminal `float` (`[N, 1]`) or 2D `TensorData` (`[N, K]`), `CompiledTensorDesignPlan` horizontally concatenates `[N, K_c]` blocks along Axis 1 (or returns a single `[N, K]` block directly when `columns.size() == 1`). Downstream domain container transforms (e.g., peri-event histogram / analog-grid transforms in [`Entity Phase 6A`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation)) plug in as separate one-transform-per-commit modules later without modifying `TensorDesign`.

---

## 4. Remaining Phased Execution Checklist & Verification Gates

*(Every sub-phase below is scoped to a single cohesive responsibility and leaves the entire repository compiling and passing tests after each commit.)*

### Phase 1: `Entity`, `GatherResult`, & Modular `TransformsV2` Primitives *(✅ Complete)*
- [x] **1.0 & `1a–1h` (+ Gate 1):** Completed and verified (`73/73` CTest suites); archived in [`tensor_design_v2_refactor_completed.md`](tensor_design_v2_refactor_completed.md).

### Phase 1.5: Remaining Modular `TransformsV2` & `DataManager` Micro-Prerequisites (`[STANDALONE-PREREQ]`)
*(One modular transform/reduction or guard + dedicated unit test per commit.)*

- [x] **1i. Promote `PointCoordinate` to Element Transform (`Point2D<float> -> float`) (`src/TransformsV2/algorithms/PointCoordinate/`):** Convert `PointCoordinate` in `PointCoordinate.{hpp,cpp}` and `RegisterPointTransforms.cpp` from `RegisterContainerTransform<PointData, RaggedAnalogTimeSeries, PointCoordinateParams>` to `RegisterTransform<Point2D<float>, float, PointCoordinateParams>` (retaining `PointData -> RaggedAnalogTimeSeries` via automatic L1-batched container lifting while unlocking `PointEntity` rows, `CalculateMaskCentroid -> PointCoordinate`, and `ExtractLinePoint -> PointCoordinate`); add dedicated `PointCoordinate.test.cpp`.
- [x] **1j. Add `FirstValue` (`& FirstValueRaw`) Range Reduction (`src/TransformsV2/algorithms/RangeReductions/`):** Implement `firstValue` (`span<TimeValuePoint> -> float`) and `firstValueRaw` (`span<float> -> float`) (`quiet_NaN` on empty span) in `ValueRangeReductions.hpp`, register `"FirstValue"` and `"FirstValueRaw"` in `RegisteredRangeReductions.cpp`, and add dedicated unit tests so 1-tick spatial/ragged slice columns (`FilterInInterval("nose_kp") -> PointCoordinate("X") -> RangeReduction("FirstValue")`) work out of the box.
- [ ] **1k. Monotonic `ClockTicks` Guard in `DerivedTimeFrame` & Lightweight `PipelineDescriptor.hpp` Split (`src/DataManager/`, `src/TransformsV2/io/`):** Enforce non-decreasing `ClockTicks` in `createDerivedTimeFrame` (`src/DataManager/utils/DerivedTimeFrame.cpp` + unit test in `DerivedTimeFrame.test.cpp` for overlapping intervals with `IntervalEdge::END`); extract pure DTO structs (`PipelineDescriptor`, `PipelineStepDescriptor`, `PreReductionStepDescriptor`, `RangeReductionStepDescriptor`, `PipelineMetadata`) into `src/TransformsV2/io/PipelineDescriptor.hpp` (re-exported by `PipelineLoader.hpp`).

### Phase 2: `TensorDesign` v2 Core Engine, Built-In Presets, & `CompiledShadowDag` Unification
*(Sequenced so `Tier 2` and `Tier 3` build cleanly after every sub-step without a multi-thousand-line flag-day commit.)*

- [ ] **2a. Implement `CompiledTensorDesignPlan` & v2 Row/Column Spec Types (`src/TensorDesign/CompiledTensorDesignPlan.{hpp,cpp}`):** Add v2 `RowSourceKind` (`None`, `EntityContainer`, `EntityGroup`, `ClockGrid`), `RowSourceSpec` (+ optional `row_pipeline`), `ColumnSpec` (`{ name, pipeline }`), and `CompiledTensorDesignPlan` (`compileFromSpec`, `compileFromOpNode`, `rowInputDescriptor`, `buildLazy`, `rebuildLazy`, `evaluateMaterialized`, `provenance`) additively alongside v1 callers:
  - Support all 5 `EntityTrackedContainer` row domains, homogeneous `EntityGroup` (discrete element groups + `ContainerCohort`), `ClockGrid` (`16 B` `DenseTimeIndexStorage` or `AnalogTimeSeries` `TimeIndexStorage`), and optional `row_pipeline` (`RowDescriptor::EntityId` on 1:1 / `BitmaskSurvivor1To1`, `RowDescriptor::Ordinal` on synthesized/unbound).
  - Support scalar (`-> float` `[N, 1]`) and multi-column (`-> TensorData` `[N, K]`) column pipelines with horizontal Axis-1 concatenation, memoized `GatherResult<X>` views across sibling columns sharing `(window_geometry, source_id)`, Level-1 `VersionedEntityId` + Level-2 `resolveBatchEditVersions` dirty-row caching + Level-3 `rebuildLazy` carryover, owner-container `TensorColumnInvalidation` wiring, and `"TensorDesign"` `OpNode` provenance (`mapping_input_slot = 0U`, `max`-envelope `CouplingStencil`).
  - Add comprehensive unit tests in `tests/TensorDesign/test_compiled_tensor_design_plan.cpp`.
- [ ] **2b. Cut `TensorDesignBuilder`, Built-In Presets, `BuildTensorDesign`, & `Diagnostics::CompiledShadowDag` Over to v2 (+ Gate 2):**
  - Switch `TensorDesignSpec`, `TensorDesignBuilder` (`parseDesignJson`, `serializeDesignJson`, `buildTensor`, `registerDesignedTensor`, `populateDataManager`), `DesignPresetRegistry` (`whisker_contact_feature_table`), `ColumnRecipePresetRegistry` / `BuiltInPresets` (`mean_value`, `event_count`, `event_presence`, `analog_sample`, `point_xy`, `multi_point_xy`, `trial_relative_event_count` lowered directly to v2 `ColumnSpec` expansions), and `BuildTensorDesign` (`commands::registerCommandSubPayloadValidator`) to `CompiledTensorDesignPlan`.
  - Route `src/Diagnostics/ShadowDag/CompiledShadowDag.cpp` `"TensorDesign"` `OpNode`s through `CompiledTensorDesignPlan::compileFromOpNode` + `evaluateMaterialized`, deleting `CompiledShadowDag.cpp`'s ~270-line duplicate evaluator.
  - Migrate `tests/TensorDesign/*` directly to v2 JSON (keeping minimal adapter glue in `TensorDesigner` / `ColumnConfigDialog` / fuzzers if needed until Phase 3a so the full build stays green) and verify **Gate 2** (`arch-reviewer`, `run-clang-tidy`, `ctest -R "TensorDesign|TransformsV2|Diagnostics|Entity"`).

### Phase 3: `TensorDesigner` UI Simplification & Clean v1 Plumbing Deletion
- [ ] **3a. Update `TensorDesigner` & `ColumnConfigDialog` (`src/WhiskerToolbox/DataInspector_Widget/TensorData/`):** Replace the 5-mode `DesignerRowType` combo with `EntityContainer` / `EntityGroup` / `ClockGrid` (`RowSourceSpec`), remove the separate row-modifier, `interval_property`, and `pipeline_value_bindings` dialog widgets, drive column pipeline editing and validation from `CompiledTensorDesignPlan::rowInputDescriptor` + `resolveRowPipelineTypeChain` / `rowPipelineProducesColumnBlock`, replace legacy `convert_data_type_to_string` with `dataTypeClassName` / `dataTypeDisplayName`, and update `ColumnConfigDialog.test.cpp`.
- [ ] **3b. Delete Retired v1 Plumbing (+ Gate 3):** Delete `src/TransformsV2/extension/gatherResult/RowGatherGeometry.{hpp,cpp}`, `ColumnRecipe::row_pipeline_json`, `ColumnRecipe::pipeline_value_bindings`, `PipelineValueBindingRecipe`, `ColumnRecipe::interval_property`, `IntervalProperty`, `buildIntervalPropertyProvider`, `IRowModifier`, `RowModifierRegistry`, `EffectiveRowType`, and `AggregatorCompositionRules`; update `tests/TransformsV2/test_tensor_column_builders.test.cpp`; and verify **Gate 3** (`arch-reviewer`, `run-clang-tidy`, `ctest -R "TensorDesign|TransformsV2|ColumnConfigDialog|DataInspector|Diagnostics"`).

### Phase 4: Shared Stochastic Fixtures & Dual-Engine Fuzzing (`Google FuzzTest` + `ShadowOracle` v2)
- [ ] **4a. Shared `TensorDesignFuzzFixtures` & `fuzz_tensor_design_registry` (`tests/shared/stochastic/`, `tests/fuzz/integration/TensorDesign/`):** Implement multi-clock workspace synthesis (`primary_clock_mode`, `secondary_clock_mode`, derived/linear/stub clocks), `RowSourceSpec × ColumnSpec` synthesis across all 5 discrete `EntityKind`s + `EntityGroup` (element & `ContainerCohort`) + `ClockGrid` + controlled negative `TypeChainResolver` mismatches, `verifyDesignedTensorInvariants` (`getColumn`, `materializeFlat`, lazy-vs-materialized bitwise parity, dirty-row mutation parity, post-`RenameData` re-evaluation), `FuzzTypedTensorDesignExecution`, and `FuzzArbitraryTensorDesignJson`.
- [ ] **4b. Enroll `BuildTensorDesign` in `ShadowOracle` v2 (`32 / 32` Commands + `Laws M1 & M2`), Gate 4, & Documentation Sync:** Register `BuildTensorDesign` in `CommandFuzzCatalog.cpp` and `ScratchPipelineSynthesizer.cpp`; implement `verifyTensorDesignMetamorphicLineage` in `MetamorphicLineageVerifier.cpp` via `OverlayPayloadProvider` + `CompiledTensorDesignPlan::evaluateMaterialized` (`0` `EntityRegistry` allocations); add `TensorDesignFuzzCoverage.test.cpp`; enroll in `tools/ci/run_nightly_fuzz.py`; verify **Gate 4** (`60 s` local `fuzz_tensor_design_registry` burn, `1,000`-seed `RegistryCommandFuzzer`, `python3 tools/ci/run_nightly_fuzz.py --profile smoke`, `run-clang-tidy`); and sync `TensorDesignBuilder.qmd`, `TensorColumnBuilders.qmd`, `fuzzing.qmd`, and sibling roadmaps (retiring `tensor_design_hardening_and_fuzzing_roadmap.md`).

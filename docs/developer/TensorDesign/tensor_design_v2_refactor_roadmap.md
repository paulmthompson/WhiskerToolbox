# `TensorDesign` v2 Refactor Roadmap: Unified Row Sources & `TransformsV2` Column Pipelines (`[STANDALONE-PREREQ]`)

> **Status:** Active — **Phases 1 & 1.5 (`1.0` & `1a–1k` + Gate 1) Complete** (archived in [`tensor_design_v2_refactor_completed.md`](tensor_design_v2_refactor_completed.md)); **Phases 2–4 Active** (`[STANDALONE-PREREQ]` superseding [`tensor_design_hardening_and_fuzzing_roadmap.md`](tensor_design_hardening_and_fuzzing_roadmap.md) ahead of [`Entity Phase 6`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation) and [`Diagnostics Levels 1.6–5`](../architecture/uncertainty_and_diagnostics_roadmap.md#3-cumulative-implementation-plan-levels-15)).  
> **Core Thesis:** **`TensorDesignSpec::row_source` points to a workspace input (`DataContainer`, `TimeFrame`, or `EntityGroup` + optional `row_pipeline`); every `ColumnSpec` is ONE type-checked `TransformsV2` `TransformPipeline` (`RowInputDescriptor -> ... -> float | TensorData [N, K]`); and `CompiledTensorDesignPlan` deterministically derives the output `TensorData`'s Axis-0 metadata (`tensor.rowType()` $\in$ `{ EntityId, TimeFrameIndex, Ordinal }`).**  
> **Completed Diary & Shipped Phase 1 / 1.5 Signatures:** [`tensor_design_v2_refactor_completed.md`](tensor_design_v2_refactor_completed.md)  
> **Related Docs:** [`TensorDesignBuilder` (`TensorDesignBuilder.qmd`)](TensorDesignBuilder.qmd) · [`TensorColumnBuilders` (`../transforms_v2/TensorColumnBuilders.qmd`)](../transforms_v2/TensorColumnBuilders.qmd) · [Entity & Lineage v2 Roadmap (`../Entity/entity_lineage_v2_roadmap.md`)](../Entity/entity_lineage_v2_roadmap.md) · [`ShadowOracle` v2 Roadmap (`../Entity/shadow_oracle_v2_roadmap.md`)](../Entity/shadow_oracle_v2_roadmap.md) · [Uncertainty & Diagnostics Roadmap (`../architecture/uncertainty_and_diagnostics_roadmap.md`)](../architecture/uncertainty_and_diagnostics_roadmap.md) · [Workspace JSON Config Loading Roadmap (`../DataManager/IO/json_config_loading_refactor_roadmap.md`)](../DataManager/IO/json_config_loading_refactor_roadmap.md)

---

## 1. Motivation & 3-Stage Dataflow (`Input Spec` $\to$ `Pipeline Step-0` $\to$ `Output TensorData`)

`TensorDesign` v1 predated `EntityRegistry`, `TensorData`'s `RowType::EntityId`, `ProvenanceDag` (`OpNode`), physical `ClockTicks` container queries, and `OverlayPayloadProvider`. As a result, v1 conflated input selection with output row types across five `RowType`s (`Interval`, `Timestamp`, `DerivedFromSource`, `TimeFrame`, and an unimplemented `Ordinal` stub), accumulated three nested string-encoded mini-DAGs per column (`pipeline_json`, `row_pipeline_json`, `pipeline_value_bindings[].source_pipeline_json`, plus `interval_property`), maintained a parallel UI composition type system (`IRowModifier`, `EffectiveRowType`, `AggregatorCompositionRules`), and duplicated ~270 lines of `TensorDesign` evaluation inside [`CompiledShadowDag.cpp`](../../../src/Diagnostics/ShadowDag/CompiledShadowDag.cpp).

### Clean Separation of Input Source vs. Pipeline Step-0 Input vs. Output `TensorData::rows()`

`TensorDesign` v2 separates **where rows come from in the workspace** (the *input* recipe in `TensorDesignSpec.hpp`) from **what Step 0 of each column pipeline receives** (`RowInputDescriptor` in `TypeChainResolver.hpp`) and **what Axis-0 metadata is stored on the built output `TensorData`** (`tensor.rows()` / `tensor.rowType()`, defined by Tier-1 [`RowDescriptor.hpp`](../../../src/DataObjects/Tensors/RowDescriptor.hpp)):

1. **Stage 1 — Input Row Source (`TensorDesignSpec::row_source`, Tier 2 `TensorDesignSpec.hpp`):**
   Names * strictly which workspace registry handle seeds the table*, mapping **1-to-1** to a single lookup key on `RowSourceSpec`:
   - **`RowSourceKind::DataContainer` (`data_key`):** Any supported `DataObject` in `DataManager` (`DigitalIntervalSeries`, `DigitalEventSeries`, `LineData`, `MaskData`, `PointData`, or `AnalogTimeSeries`), optionally followed by a table-wide `row_pipeline`.
   - **`RowSourceKind::TimeFrame` (`time_key`):** All `0..N-1` frames of a registered `TimeFrame` clock in `DataManager`.
   - **`RowSourceKind::EntityGroup` (`group_id`):** A homogeneous `EntityGroup` in `EntityGroupManager` (either a `GroupRole::ContainerCohort` population where `1 container = 1 row`, such as 400 sorted spike units, or a homogeneous discrete element group).
2. **Stage 2 — Column Pipeline Step-0 Input (`Transforms::V2::RowInputDescriptor`, Tier 2 `TypeChainResolver.hpp`):**
   Running Stage 1 yields $N$ row items with a concrete Step-0 value type (`ClockTicksInterval`, `ClockTicks`, `Line2D`, `Mask2D`, `Point2D<float>`, or a cohort container type) plus an optional `EntityKind`. Every `ColumnSpec::pipeline` is a **single `PipelineDescriptor`** statically validated from that `RowInputDescriptor` to terminal **`float` (`[N, 1]`)** or **2D `TensorData` (`[N, K]`)** via `rowPipelineProducesColumnBlock`.
3. **Stage 3 — Output `TensorData` Row-Axis Metadata (`tensor.rows()` / `tensor.rowType()`, Tier 1 `RowDescriptor.hpp`):**
   The caller never specifies an output row type in `TensorDesignSpec`; `CompiledTensorDesignPlan` deterministically constructs the output `TensorData`'s `RowDescriptor`:
   - **`RowType::EntityId` (`RowDescriptor::fromEntityIds`):** Emitted whenever each output row carries a valid `EntityId` (`DataContainer` on a bound discrete container with an identity or 1-to-1 survivor-filtering `row_pipeline`, or `EntityGroup`). Retains `EntityId`s (`8 B/row`) + parallel SoA `edit_version`s (`4 B/row`) for dirty-row caching, `EntityGroup` / `ConditionFactor` comparisons, `MLCore` (`filterRows`), `ScatterPlotWidget`, and Parquet export.
   - **`RowType::TimeFrameIndex` (`RowDescriptor::fromTimeIndices`):** Emitted when rows represent sample indices on a clock (`RowSourceKind::TimeFrame` via `16 B` `DenseTimeIndexStorage`, or `RowSourceKind::DataContainer` pointing to an `AnalogTimeSeries`), avoiding `20 MB` `TimeEntity` allocations on million-sample signal matrices feeding `TensorCAR`, `TensorWhitening`, `TensorCentralDifference`, and `TensorToAnalog`.
   - **`RowType::Ordinal` (`RowDescriptor::createOrdinal(N)`):** Emitted automatically whenever output rows carry neither `EntityId`s nor clock sample indices—specifically when `row_pipeline` synthesizes new sub-items without 1:1 `EntityId` retention (e.g., `EventToInterval`, `SubdivideDigitalIntervals`) or when evaluating over unbound containers (`EntityId == 0`, including perturbed shadow draws in `CompiledShadowDag`).

| **Stage 1: Input `RowSourceSpec` (`TensorDesignSpec`)** | Active Field | **Stage 2: Pipeline Step-0 Input (`RowInputDescriptor`)** | **Stage 3: Output `TensorData::rows()` (`tensor.rowType()`)** |
| :--- | :---: | :--- | :--- |
| `DataContainer` (bound discrete container; identity or 1:1 filter `row_pipeline`) | `data_key` | `ClockTicksInterval`, `ClockTicks`, `Line2D`, `Mask2D`, or `Point2D<float>` (+ `EntityKind`) | `RowType::EntityId` |
| `DataContainer` (unbound discrete container, e.g. `OverlayPayloadProvider` shadow draw) | `data_key` | Same concrete element type (`entity_kind = nullopt`) | `RowType::Ordinal` |
| `DataContainer` + synthesizing `row_pipeline` (e.g. `EventToInterval`, `SubdivideDigitalIntervals`) | `data_key` | Output element type of `row_pipeline` (`entity_kind = nullopt`) | `RowType::Ordinal` |
| `DataContainer` (`AnalogTimeSeries`) | `data_key` | `ClockTicks` (`entity_kind = nullopt`) | `RowType::TimeFrameIndex` *(reuses `AnalogTimeSeries` `TimeIndexStorage`)* |
| `TimeFrame` | `time_key` | `ClockTicks` (`entity_kind = nullopt`) | `RowType::TimeFrameIndex` *(`16 B` `DenseTimeIndexStorage(0..N-1)`)* |
| `EntityGroup` (`ContainerCohort` or homogeneous element group) | `group_id` | Cohort container type (e.g. `DigitalEventSeries`) or element type (+ `EntityKind`) | `RowType::EntityId` |

```mermaid
flowchart LR
    subgraph Stage1["Stage 1: Input Spec (TensorDesignSpec::row_source)"]
        S1["RowSourceKind\n• DataContainer (data_key)\n• TimeFrame (time_key)\n• EntityGroup (group_id)\n+ optional row_pipeline"]
    end

    subgraph Stage2["Stage 2: Column Pipelines (CompiledTensorDesignPlan)"]
        S2["RowInputDescriptor -> ColumnSpec::pipeline\n• Pure Element: 512-elem L1 batch (0 views)\n• Instant Sample: SampleAtTick / same-clock scan\n• Sub-DataObject Slice: memoized GatherResult<X>\n-> float [N, 1] | TensorData [N, K]"]
    end

    subgraph Stage3["Stage 3: Output TensorData (Tier 1)"]
        S3["TensorData [N, sum(K_c)]\n+ derived tensor.rows() (RowDescriptor):\n• RowType::EntityId\n• RowType::TimeFrameIndex\n• RowType::Ordinal"]
    end

    S1 --> S2 --> S3
```

---

## 2. Remaining Architectural Design (Parnas + LLVM + Google)

*(Completed Phase 1 & 1.5 primitives in `Entity`, `GatherResult`, `DataManager`, and `TransformsV2` (`resolveBatchEditVersions`, `createFromClockTicksWindows`, `IntervalToTick`, `TickToInterval`, `IntervalMetric`, `EntityTimestamp`, `FilterInInterval`, `SampleAtTick`, `PointCoordinate`, `FirstValue`, `PipelineDescriptor.hpp`, 7-container `GatherPipelineExecutor`, and `RowInputDescriptor` `TypeChainResolver`) are archived in [`tensor_design_v2_refactor_completed.md`](tensor_design_v2_refactor_completed.md).)*

### 1. Module Secrets, Tier Placement, & Explicit Non-Goals (Parnas)

* **Owning Modules & Tiers for Remaining Phases (`2–4`):**
  * **`TensorDesign` (`Tier 2` — `src/TensorDesign/`):**
    * Owns `RowSourceSpec` (`DataContainer`, `TimeFrame`, `EntityGroup` + optional nested `row_pipeline`), 2-field `ColumnSpec` (`{ name, pipeline }`), and `CompiledTensorDesignPlan` (`buildLazy`, `rebuildLazy`, `evaluateMaterialized`, `compileFromSpec`, `compileFromOpNode`).
    * Stores **only `EntityId`s (`8 B/row`) + parallel SoA `std::vector<std::uint32_t> row_edit_versions` (`4 B/row`)** on entity-backed row axes (`0` copies of `Line2D` or `ClockTicksInterval` payloads), powering the **3-level exact cache**:
      1. *Level 1 — Container & clock `VersionedEntityId` short-circuit ($O(1)$)*: instant column hit when upstream container/clock revisions match.
      2. *Level 2 — Dirty-row partial recompute ($O(N)$ single-lock version compare via `EntityRegistry::resolveBatchEditVersions`, $O(\Delta N)$ compute)*: tombstoned rows (`version == 0`) write `quiet_NaN`, unchanged rows reuse cached floats, and only version-bumped rows re-evaluate.
      3. *Level 3 — Incremental table rebuild (`rebuildLazy`, $O(\Delta N)$)*: carries over cached floats for all surviving `(EntityId, edit_version)` rows whose external `VersionedEntityId`s match.
    * Shares memoized zero-copy `GatherResult<X>` views across sibling `ColumnSpec`s that slice the same `(window_geometry, source_id)` (`0` `EntityRegistry` locks/allocations).
    * Subscribes `TensorColumnInvalidation` (`LazyInvalidationRelay`) to each column's external slice/sample `ContainerEntity` IDs plus the distinct owning `ContainerEntity` IDs of the row axis whenever `$row` is dereferenced (**never** `EntityGroupManager::getGroupObservers()`, so interactively re-grouping rows for condition comparisons causes `0` cache flushes).
    * Commits `"TensorDesign"` `OpNode`s (`slot 0` = row source with `mapping_input_slot = 0U`; `slots 1..M` = deduplicated external data containers or `ContainerCohort` member edges; unioned `max`-envelope `CouplingStencil`) and registers `"BuildTensorDesign"` in `commands::registerCommandSubPayloadValidator`.
  * **`Diagnostics` (`Tier 2` — `src/Diagnostics/ShadowDag/CompiledShadowDag.cpp`):**
    * Routes `"TensorDesign"` `OpNode` compilation and `OverlayPayloadProvider` replay through `CompiledTensorDesignPlan::compileFromOpNode` + `evaluateMaterialized`, deleting its ~270-line duplicate evaluator.
  * **`DataViews` (`Tier 3` — `src/WhiskerToolbox/DataInspector_Widget/TensorData/`):**
    * `TensorDesigner` and `ColumnConfigDialog` select `RowSourceKind` (`DataContainer`, `TimeFrame`, `EntityGroup`) and edit one type-checked `PipelineDescriptor` per column driven by `CompiledTensorDesignPlan::rowInputDescriptor` + `resolveRowPipelineTypeChain`, replacing legacy `convert_data_type_to_string` with `dataTypeClassName` / `dataTypeDisplayName`.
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
| `Tier 0` & `Tier 1` (`Entity`, `DataObjects`) | `0–1` | `None` | `None` | `None` |
| `TransformsV2` | `Tier 2` | **MODIFY (`2a-1`):** `core/TransformPipeline.hpp` (`executeElementBatch` over `steps[begin..end)`), `extension/gatherResult/GatherPipelineExecutor.hpp` (`executeContainerPipelineToScalar`) | **DELETE (Phase 3b):** `extension/gatherResult/RowGatherGeometry.{hpp,cpp}`, `ColumnRecipe::row_pipeline_json`, `ColumnRecipe::pipeline_value_bindings`, `PipelineValueBindingRecipe`, `ColumnRecipe::interval_property`, `IntervalProperty`, `buildIntervalPropertyProvider` | `None` |
| `TensorDesign` | `Tier 2` | **NEW:** `CompiledTensorDesignPlan.hpp`<br>**MODIFY:** `TensorDesignSpec.hpp` (`RowSourceKind`, `RowSourceSpec`, `ColumnSpec`, `#include "TransformsV2/io/PipelineDescriptor.hpp"`), `TensorDesignBuilder.{hpp,cpp}`, `DesignPresetRegistry.{hpp,cpp}`, `ColumnRecipePresetRegistry.{hpp,cpp}`, `Presets/BuiltInPresets.{hpp,cpp}`, `register_tensordesign_commands.cpp` (`registerCommandSubPayloadValidator`) | **DELETE (Phase 3b):** `TensorDesign::RowType` (`DerivedFromSource`, `Ordinal`, etc.), `IRowModifier`, `RowModifierRegistry`, `EffectiveRowType`, `AggregatorCompositionRules`, `ColumnOutputKind`, `GatheredOutputType` | `None` (`0` `JsonPipeline` link) |
| `Diagnostics` | `Tier 2` | `None` (`ShadowDag/CompiledShadowDag.cpp` delegates `"TensorDesign"` `OpNode`s to `CompiledTensorDesignPlan`) | **DELETE (Phase 2b):** ~270-line private `CompiledTensorDesignNode` / `extractRowAxisFromPayload` / `sampleFloatSeriesAtRowTimes` duplicate engine | `None` |
| `DataViews` (`TensorDesigner`) | `Tier 3` | **MODIFY:** `TensorDesigner.{hpp,cpp}`, `ColumnConfigDialog.{hpp,cpp}` (3-mode `RowSourceKind` selector + single type-checked `ColumnSpec` pipeline editor) | **DELETE (Phase 3a):** `DesignerRowType` 5-mode enum, row-modifier combo/stitcher, `interval_property` group, and `pipeline_value_bindings` dialog plumbing | `None` |
| `fuzz_tensor_design_registry` & `test_entity_state_machine` | `Test` | **NEW:** `tests/shared/stochastic/TensorDesignFuzzFixtures.hpp`, `tests/Entity/oracle_v2/TensorDesignFuzzCoverage.test.cpp`<br>**MODIFY:** `CommandFuzzCatalog.hpp`, `ScratchPipelineSynthesizer.hpp`, `MetamorphicLineageVerifier.hpp` | Retire obsolete static 10-pair `FuzzScalarPresetComposition` stub | `None` |

---

### 3. Literal C++ Header Sketches for Remaining Phases (Google)

```cpp
// MODIFY: src/TransformsV2/core/TransformPipeline.hpp & GatherPipelineExecutor.hpp (Phase 2a-1)
// Keeps ElementRegistry / IParamExecutor / BatchVariant ping-ponging inside TransformsV2 so
// TensorDesign never duplicates executor or RangeReduction dispatch loops.
class TransformPipeline {
public:
    [[nodiscard]] std::expected<BatchVariant, PipelineError> executeElementBatch(
            BatchVariant input,
            ComputeContext const & ctx = {},
            std::size_t begin_step = 0U,
            std::optional<std::size_t> end_step = std::nullopt) const;
};

namespace Neuralyzer::Gather {
[[nodiscard]] std::expected<float, Transforms::V2::PipelineError>
executeContainerPipelineToScalar(
        DataTypeVariant const & source,
        Transforms::V2::TransformPipeline const & pipeline,
        Transforms::V2::ComputeContext const & ctx = {});
} // namespace Neuralyzer::Gather


// MODIFY: src/TensorDesign/TensorDesignSpec.hpp (Phase 2a-2 / 2b)
// Pure INPUT design recipe: selects a workspace row source (1-to-1 with active handle field) +
// optional row_pipeline + per-column TransformPipeline descriptors.
// (Output TensorData row-axis metadata `tensor.rows()` / `RowType` in Tier-1 `RowDescriptor.hpp`
// is derived automatically by `CompiledTensorDesignPlan` — never specified here.)
#ifndef TENSOR_DESIGN_SPEC_HPP
#define TENSOR_DESIGN_SPEC_HPP

#include "TransformsV2/io/PipelineDescriptor.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Neuralyzer::TensorDesign {

/// Which workspace registry seeds the table's rows (1-to-1 with the active key field on RowSourceSpec).
enum class RowSourceKind : std::uint8_t {
    None = 0,
    DataContainer = 1, ///< `DataManager` data object via `data_key` (discrete containers or `AnalogTimeSeries`)
    TimeFrame = 2,     ///< `DataManager` clock via `time_key` (dense `0..N-1` frames)
    EntityGroup = 3    ///< `EntityGroupManager` group via `group_id` (`ContainerCohort` or homogeneous elements)
};

struct RowSourceSpec {
    RowSourceKind kind = RowSourceKind::None;
    std::string data_key;       ///< Active iff `kind == RowSourceKind::DataContainer`
    std::string time_key;       ///< Active iff `kind == RowSourceKind::TimeFrame`
    std::uint64_t group_id = 0U;///< Active iff `kind == RowSourceKind::EntityGroup` (`GroupId::id`)
    /// Optional table-wide Row TransformPipeline applied to the input source before columns run.
    std::optional<Transforms::V2::Examples::PipelineDescriptor> row_pipeline{};
};

struct ColumnSpec {
    std::string name;       ///< Column name (for `-> float`) or prefix/block label (for `-> TensorData [N, K]`)
    std::string source_key; ///< Optional external container key sliced via `GatherResult` (empty = direct row pipeline)
    /// Optional pure element pipeline mapping each row (`RowInputDescriptor`) -> `ClockTicksInterval` when `source_key` is set.
    std::optional<Transforms::V2::Examples::PipelineDescriptor> window_pipeline{};
    bool half_open = false; ///< When `true` (and `source_key` is set), slices `[start, end)` half-open `ClockTicks` windows
    /// Pipeline producing `float` | `TensorData [N, K]` (directly on the row when `source_key` is empty, or on each gathered `source_key` slice).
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
    std::uint8_t row_kind_selector = 0;   ///< DataContainer (5 discrete types + AnalogTimeSeries), TimeFrame, EntityGroup, + negative None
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

1. **Pure Input `RowSourceKind` vs. Derived Output `TensorData::rows()` (`RowType`):** `RowSourceKind` (`DataContainer`, `TimeFrame`, `EntityGroup`) describes **only** which workspace registry seeds the rows (each mapping 1-to-1 to `data_key`, `time_key`, or `group_id`), never smuggling output `TensorData` row-axis metadata into the input enum. `CompiledTensorDesignPlan` derives the output `TensorData`'s `RowDescriptor` (`RowType::EntityId` whenever output rows carry valid `EntityId`s; `RowType::TimeFrameIndex` for `TimeFrame` or `AnalogTimeSeries` sample grids; `RowType::Ordinal` when `row_pipeline` synthesizes sub-items or inputs are unbound).
2. **Ephemeral Trial-Slice Views vs. Persistent `ContainerCohort` Rows:** Persistent containers in an `EntityGroup` (`ContainerCohort`) use their existing `ContainerEntity` `EntityId`s as rows, whereas ephemeral per-trial sub-container views sliced by `FilterInInterval` remain unbound (`EntityId{0}`), zero-copy `GatherResult<X>` views (`0` `EntityRegistry` locks across $K = 1{,}000$ shadow draws).
3. **Owner-Container Observer Wiring (Not `EntityGroupManager::getGroupObservers()`):** A built `TensorData`'s row axis is snapshotted at build time (`num_rows = N`), so interactively re-grouping rows for condition comparisons must **not** flush lazy column caches. Columns on `EntityGroup` tables subscribe `TensorColumnInvalidation` to the distinct owning `ContainerEntity` IDs of the snapshotted row entities (when `$row` is dereferenced) plus any external `FilterInInterval` / `SampleAtTick` target `ContainerEntity` IDs.
4. **Clean v2 JSON Schema Cut & Nested `PipelineDescriptor` Objects:** `ColumnSpec::pipeline` and optional `RowSourceSpec::row_pipeline` serialize directly as nested `PipelineDescriptor` JSON objects via `reflect-cpp` (supporting `Commands` `--var` substitution), with zero legacy v1 JSON translation shim once v1 plumbing is deleted in Phase 3b.

---

## 3. End-to-End Row Domains & Canonical Scenarios

### Input Source $\to$ Step-0 Type $\to$ Output `TensorData::rows()` & Column Examples

| **1. Input `RowSourceSpec`** | **2. Step-0 `T_row`** | **3. Output `tensor.rowType()`** | **4. Example Column (`ColumnSpec::pipeline`)** | **5. Execution Shape** |
| :--- | :--- | :--- | :--- | :--- |
| `DataContainer("masks")` | `Mask2D` (`MaskEntity`) | `RowType::EntityId` | `MaskSkeletonize -> MaskToLine -> CalculateLineLength` | 512-elem L1 batch (`0` views) |
| `DataContainer("whiskers")` | `Line2D` (`LineEntity`) | `RowType::EntityId` | `CalculateLineCurvature` (`position = 0.5`) | 512-elem L1 batch (`0` views) |
| `DataContainer("keypoints")` | `Point2D<float>` (`PointEntity`) | `RowType::EntityId` | `PointCoordinate` (`coordinate = "X"`) | 512-elem L1 batch (`0` views) |
| `DataContainer("contacts")` | `ClockTicksInterval` (`IntervalEntity`) | `RowType::EntityId` | `IntervalMetric(DurationTicks)` | 512-elem L1 batch (`0` views) |
| `DataContainer("contacts")` | `ClockTicksInterval` (`IntervalEntity`) | `RowType::EntityId` | `source_key: "curvature"`, `pipeline: RangeReduction("MeanValue")` | Memoized `GatherResult<Analog>` |
| `DataContainer("contacts")` | `ClockTicksInterval` (`IntervalEntity`) | `RowType::EntityId` | `source_key: "masks"`, `pipeline: CalculateMaskArea -> RangeReduction("MaxValue")` | Memoized `GatherResult<MaskData>` |
| `DataContainer("contacts")` | `ClockTicksInterval` (`IntervalEntity`) | `RowType::EntityId` | `IntervalToTick(Start) -> SampleAtTick("angle")` | Bulk `ClockTicks` sample (`0` views) |
| `DataContainer("whiskers")` | `Line2D` (`LineEntity`) | `RowType::EntityId` | `EntityTimestamp -> SampleAtTick("lfp")` | Bulk `ClockTicks` sample (`0` views) |
| `DataContainer("contacts")` | `ClockTicksInterval` (`IntervalEntity`) | `RowType::EntityId` | `source_key: "nose_kp"`, `window_pipeline: IntervalToTick(Start) -> TickToInterval(0, 0)`, `pipeline: PointCoordinate("X") -> RangeReduction("FirstValue")` | 1-tick `GatherResult<PointData>` view |
| `DataContainer("contacts")` | `ClockTicksInterval` (`IntervalEntity`) | `RowType::EntityId` | `source_key: "spikes"`, `window_pipeline: IntervalToTick(Start) -> TickToInterval(pre=50, post=150)`, `pipeline: RangeReduction("EventCount")` | Memoized `GatherResult<Event>` *(preserves pre-onset `[-50, 0)` spikes)* |
| `DataContainer("stimuli")` | `ClockTicks` (`EventEntity`) | `RowType::EntityId` | `source_key: "lfp"`, `window_pipeline: TickToInterval(pre=100, post=200)`, `pipeline: RangeReduction("MaxValue")` | `GatherResult<Analog>` on event rows |
| `DataContainer("stimuli")` + `row_pipeline: EventToInterval` | `ClockTicksInterval` (`nullopt`) | `RowType::Ordinal` | `source_key: "spikes"`, `pipeline: RangeReduction("EventCount")` | `GatherResult<Event>` on synthesized windows |
| `DataContainer("lfp")` (`AnalogTimeSeries`) | `ClockTicks` (`nullopt`) | `RowType::TimeFrameIndex` | `SampleAtTick("angle")` | $O(N)$ same-clock copy or bulk `ClockTicks` scan |
| `TimeFrame("camera")` | `ClockTicks` (`nullopt`) | `RowType::TimeFrameIndex` | `SampleAtTick("lfp")` | $O(N)$ same-clock copy or bulk `ClockTicks` scan |
| `EntityGroup(cohort_400_units)` | `DigitalEventSeries` (`ContainerEntity`) | `RowType::EntityId` | `RangeReduction("EventCount")` | Direct per-unit container evaluation |

---

### Scenario 1: Multi-Line `LineData` Features (`DataContainer("whiskers")` $\to$ Output `RowType::EntityId`)

`"whiskers"` (`LineData` on `"camera"`) holds `5` tracked lines across `2` frames (`[e_101, e_102, e_103]` at frame `10`; `[e_104, e_105]` at frame `11`). Every entity-backed output tensor shares the same internal `FrozenEntityRowAxis` (`8 B` `EntityId` + `4 B` `edit_version` per row, `0` payload copies):

```cpp
struct FrozenEntityRowAxis {
    VersionedEntityId row_container_vid;                     // {containerId("whiskers"), whiskers->version()} (0 for multi-container group)
    VersionedEntityId row_clock_vid;                         // {clockId("camera"), camera_tf_version}
    EntityKind row_entity_kind;                              // EntityKind::LineEntity
    std::shared_ptr<std::vector<EntityId> const> entity_ids; // [e_101..e_105] (N = 5)
    std::vector<std::uint32_t> build_edit_versions;          // Queried in 1 lock via EntityRegistry::resolveBatchEditVersions
    RowDescriptor output_row_descriptor;                     // Output TensorData::rows() -> RowDescriptor::fromEntityIds(entity_ids, camera_tf)
    bool is_full_single_container = true;
};
```

```json
{
  "tensor_key": "whisker_line_features",
  "row_source": { "kind": "DataContainer", "data_key": "whiskers" },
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

### Scenario 2: Cross-Clock Overlapping Trial Spike Counts (`DataContainer("trials")` $\to$ Output `RowType::EntityId`)

`"trials"` (`DigitalIntervalSeries` on `30 Hz` `"camera"`, `1` frame = `1,000` `ClockTicks`) has overlapping intervals `e_201 = [10'000, 90'000]` and `e_202 = [20'000, 40'000]`; `"spikes"` (`DigitalEventSeries` on `30 kHz` `"ephys"`) is sliced around three anchors:

```json
{
  "tensor_key": "trial_anchor_spike_counts",
  "row_source": { "kind": "DataContainer", "data_key": "trials" },
  "columns": [
    {
      "name": "spikes_start_pm300",
      "source_key": "spikes",
      "window_pipeline": {
        "steps": [
          { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "Start", "offset": 0 } },
          { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } }
        ]
      },
      "pipeline": {
        "range_reduction": { "reduction_name": "EventCount" }
      }
    },
    {
      "name": "spikes_end_pm300",
      "source_key": "spikes",
      "window_pipeline": {
        "steps": [
          { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "End", "offset": 0 } },
          { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } }
        ]
      },
      "pipeline": {
        "range_reduction": { "reduction_name": "EventCount" }
      }
    },
    {
      "name": "spikes_post_end_30k_pm300",
      "source_key": "spikes",
      "window_pipeline": {
        "steps": [
          { "step_id": "anchor", "transform_name": "IntervalToTick", "parameters": { "anchor": "End", "offset": 30000 } },
          { "step_id": "win",    "transform_name": "TickToInterval", "parameters": { "pre": 300, "post": 300 } }
        ]
      },
      "pipeline": {
        "range_reduction": { "reduction_name": "EventCount" }
      }
    }
  ]
}
```

- Each column explicitly names `source_key: "spikes"`, an element-only `window_pipeline` (`ClockTicksInterval -> ClockTicksInterval`), and a container `pipeline` (`DigitalEventSeries -> EventCount -> float`), evaluating row windows via `GatherResult<DigitalEventSeries>::createFromClockTicksWindows` so Row `0` (`[89'700, 90'300]`) and Row `1` (`[39'700, 40'300]`) are **never** re-sorted by `.start` and `±300` sub-frame `ClockTicks` offsets are **never** quantized onto `"camera"`.

---

### Scenario 3: Condition-Grouped Row Partitioning & `[N, K]` `TensorData` Column Blocks

- **`EntityGroup` / `ConditionFactor` Partitioning (`0` Rebuilds):** Because Scenario 2's output `TensorData` has `tensor.rowType() == RowType::EntityId` (`[e_201, e_202]`), downstream consumers (`MLCore` `LabelSourceEntityGroups`, `ScatterPlotWidget`, summary tools) partition `tensor.rows().entityIds()` via `groups.getEntityFactorLevel(factor_id, row_ids[r])` in $O(N)$ with zero tensor rebuilds or cache invalidations when trials are re-grouped.
- **Multi-Column `TensorData [N, K]` Column Blocks:** Because `rowPipelineProducesColumnBlock` accepts terminal `float` (`[N, 1]`) or 2D `TensorData` (`[N, K]`), `CompiledTensorDesignPlan` horizontally concatenates `[N, K_c]` blocks along Axis 1 (or returns a single `[N, K]` block directly when `columns.size() == 1`). Downstream domain container transforms (e.g., peri-event histogram / analog-grid transforms in [`Entity Phase 6A`](../Entity/entity_lineage_v2_roadmap.md#phase-6-unified-tensordata-axis-contract-tensordesign-v2-entitymulti-column-pipelines--transformsv2-consolidation)) plug in as separate one-transform-per-commit modules later without modifying `TensorDesign`.

---

## 4. Remaining Phased Execution Checklist & Verification Gates

*(Every sub-phase below is scoped to a single cohesive responsibility and leaves the entire repository compiling and passing tests after each commit.)*

### Phases 1 & 1.5: `Entity`, `GatherResult`, `DataManager`, & `TransformsV2` Prerequisites *(✅ Complete)*
- [x] **1.0 & `1a–1k` (+ Gate 1):** Completed and verified; archived in [`tensor_design_v2_refactor_completed.md`](tensor_design_v2_refactor_completed.md).

### Phase 2: `TensorDesign` v2 Core Engine, Built-In Presets, & `CompiledShadowDag` Unification
*(Decomposed into small ~70–300 LOC sub-commits so `TensorDesign` delegates execution to `TransformsV2` rather than duplicating executor loops, and `Tier 2` + `Tier 3` build cleanly after every step.)*

- [x] **2a-1. `TransformPipeline` Execution Categorization, Shared Batch-Loop Refactor, `executeElementBatch`, & `executeContainerPipelineToScalar` (`src/TransformsV2/`):** Grouped `TransformPipeline`'s execution surfaces under Doxygen `@name` categories (`Container-to-Container`, `Row-Ordered Batch`, `Lazy Range and View`, and `Per-Element Scalar Value Projection`) with `@see` cross-references; factored out `compileElementBatchSteps` and `runCompiledBatchSteps` across `executeFused`, `executeFusedImpl`, `executeImpl`, `execute`, and `TransformPipeline::executeElementBatch(BatchVariant, ComputeContext const &, begin_step, end_step)` (with `512`-element L1 chunking); and exposed `Neuralyzer::Gather::executeContainerPipelineToScalar` in `GatherPipelineExecutor.{hpp,cpp}` (reused inside `executeGatheredRows`). Verified with unit tests in `tests/TransformsV2/test_row_pipeline_type_chain.test.cpp`, `arch-reviewer`, `clang-tidy`, and `ctest`.
- [x] **2a-2. Minimal Core `CompiledTensorDesignPlan` (`DataContainer` & `TimeFrame` $\to$ Scalar `float` Columns) (`src/TensorDesign/`):** Added `RowSourceKind`, `RowSourceSpec`, `ColumnSpec` (`name`, optional `source_key`, optional `window_pipeline`, `half_open`, `pipeline`), `DesignSpec` (`TensorDesignSpec.hpp`), `RowSourceExtractor.{hpp,cpp}` (isolating `EntityTrackedContainer` / `AnalogTimeSeries` / `TimeFrame` row extraction), `TransformPipeline::computeCouplingStencil()`, `Entity::Lineage::composeCouplingStencils` / `unionCouplingStencils` (`CouplingStencil.{hpp,cpp}`) & `detail/ContainerMappingDerivation.{hpp,cpp}` (relocated out of `TransformPipeline.hpp`, with `composeSequentialMappings` folded into `Entity::Lineage::composeFlatIndexMappings`), and compact `CompiledTensorDesignPlan.{hpp,cpp}` sharing **one** `(IPayloadProvider, EntityRegistry)` compiler across `compileFromSpec` and `compileFromOpNode`, plus `tests/TensorDesign/test_compiled_tensor_design_plan.cpp`.
- [x] **2a-3. Layer `row_pipeline` & `EntityGroup` (`ContainerCohort` + Element Groups) Onto `CompiledTensorDesignPlan` (`src/TensorDesign/`):** Added optional table-wide `row_pipeline` (`RowType::EntityId` on same-domain 1:1 `AffineBijection1To1`/`BitmaskSurvivor1To1` survivors, including exact `BitmaskSurvivor1To1` emission in `PruneOverlappingIntervals`; `RowType::Ordinal` on cross-domain/synthesized outputs such as `EventToInterval`) and `RowSourceKind::EntityGroup` (`GroupRole::ContainerCohort` via `executeContainerPipelineToScalar` with headless `OpNode` slot-0 replay + multi-container homogeneous discrete element groups subscribing only to owning `ContainerEntity` IDs), verified in `tests/TensorDesign/test_compiled_tensor_design_plan.cpp`.
- [x] **2a-4. Layer Multi-Column `[N, K]` `TensorData` Block Concatenation (`src/TensorDesign/`):** Added 2D `TensorData` row-source extraction (`RowSourceExtractor.cpp`) and `[N, K]` `TensorData` block column support in `CompiledTensorDesignPlan.cpp` (both direct row-container `-> TensorData` and external `source_key` `-> TensorData` pipelines, returning `[N, K]` directly when `columns.size() == 1` and horizontally concatenating along Axis 1 alongside scalar columns otherwise, with shared `LazyBlockCache` observer invalidation across lazy sub-columns), verified in `tests/TensorDesign/test_compiled_tensor_design_plan.cpp`.
- [x] **2a-5. Layer Per-Row `edit_version` Dirty-Row Cache & `rebuildLazy` (`src/TensorDesign/`):** Added isolated `DirtyRowColumnCache.{hpp,cpp}` (`Level 1` $O(1)$ `VersionedEntityId` short-circuit, `Level 2` single-lock `EntityRegistry::resolveBatchEditVersions` dirty-row partial recompute writing `quiet_NaN` on tombstoned `version == 0` rows and surviving container length changes, and `Level 3` `CompiledTensorDesignPlan::rebuildLazy` surviving-row carryover from both lazy sidecar caches and materialized `OpNode` snapshots), verified in `tests/TensorDesign/test_compiled_tensor_design_plan.cpp`.
- [ ] **2b. Cut `TensorDesignBuilder`, Built-In Presets, `BuildTensorDesign`, & `Diagnostics::CompiledShadowDag` Over to v2 (+ Gate 2):**
  - Switch `TensorDesignSpec`, `TensorDesignBuilder` (`parseDesignJson`, `serializeDesignJson`, `buildTensor`, `registerDesignedTensor`, `populateDataManager`), `DesignPresetRegistry` (`whisker_contact_feature_table`), `ColumnRecipePresetRegistry` / `BuiltInPresets` (`mean_value`, `event_count`, `event_presence`, `analog_sample`, `point_xy`, `multi_point_xy`, `trial_relative_event_count` lowered directly to v2 `ColumnSpec` expansions), and `BuildTensorDesign` (`commands::registerCommandSubPayloadValidator`) to `CompiledTensorDesignPlan`.
  - Route `src/Diagnostics/ShadowDag/CompiledShadowDag.cpp` `"TensorDesign"` `OpNode`s through `CompiledTensorDesignPlan::compileFromOpNode` + `evaluateMaterialized`, deleting `CompiledShadowDag.cpp`'s ~270-line duplicate evaluator.
  - Migrate `tests/TensorDesign/*` directly to v2 JSON (keeping minimal adapter glue in `TensorDesigner` / `ColumnConfigDialog` / fuzzers if needed until Phase 3a so the full build stays green) and verify **Gate 2** (`arch-reviewer`, `run-clang-tidy`, `ctest -R "TensorDesign|TransformsV2|Diagnostics|Entity"`).

### Phase 3: `TensorDesigner` UI Simplification & Clean v1 Plumbing Deletion
- [ ] **3a. Update `TensorDesigner` & `ColumnConfigDialog` (`src/WhiskerToolbox/DataInspector_Widget/TensorData/`):** Replace the 5-mode `DesignerRowType` combo with `DataContainer` / `TimeFrame` / `EntityGroup` (`RowSourceSpec`), remove the separate row-modifier, `interval_property`, and `pipeline_value_bindings` dialog widgets, drive column pipeline editing and validation from `CompiledTensorDesignPlan::rowInputDescriptor` + `resolveRowPipelineTypeChain` / `rowPipelineProducesColumnBlock`, replace legacy `convert_data_type_to_string` with `dataTypeClassName` / `dataTypeDisplayName`, and update `ColumnConfigDialog.test.cpp`.
- [ ] **3b. Delete Retired v1 Plumbing (+ Gate 3):** Delete `src/TransformsV2/extension/gatherResult/RowGatherGeometry.{hpp,cpp}`, `ColumnRecipe::row_pipeline_json`, `ColumnRecipe::pipeline_value_bindings`, `PipelineValueBindingRecipe`, `ColumnRecipe::interval_property`, `IntervalProperty`, `buildIntervalPropertyProvider`, `IRowModifier`, `RowModifierRegistry`, `EffectiveRowType`, and `AggregatorCompositionRules`; update `tests/TransformsV2/test_tensor_column_builders.test.cpp`; and verify **Gate 3** (`arch-reviewer`, `run-clang-tidy`, `ctest -R "TensorDesign|TransformsV2|ColumnConfigDialog|DataInspector|Diagnostics"`).

### Phase 4: Shared Stochastic Fixtures & Dual-Engine Fuzzing (`Google FuzzTest` + `ShadowOracle` v2)
- [ ] **4a. Shared `TensorDesignFuzzFixtures` & `fuzz_tensor_design_registry` (`tests/shared/stochastic/`, `tests/fuzz/integration/TensorDesign/`):** Implement multi-clock workspace synthesis (`primary_clock_mode`, `secondary_clock_mode`, derived/linear/stub clocks), `RowSourceSpec × ColumnSpec` synthesis across `DataContainer` (all 5 discrete types + `AnalogTimeSeries`), `TimeFrame`, and `EntityGroup` (element & `ContainerCohort`) + controlled negative `TypeChainResolver` mismatches, `verifyDesignedTensorInvariants` (`getColumn`, `materializeFlat`, lazy-vs-materialized bitwise parity, dirty-row mutation parity, post-`RenameData` re-evaluation), `FuzzTypedTensorDesignExecution`, and `FuzzArbitraryTensorDesignJson`.
- [ ] **4b. Enroll `BuildTensorDesign` in `ShadowOracle` v2 (`32 / 32` Commands + `Laws M1 & M2`), Gate 4, & Documentation Sync:** Register `BuildTensorDesign` in `CommandFuzzCatalog.cpp` and `ScratchPipelineSynthesizer.cpp`; implement `verifyTensorDesignMetamorphicLineage` in `MetamorphicLineageVerifier.cpp` via `OverlayPayloadProvider` + `CompiledTensorDesignPlan::evaluateMaterialized` (`0` `EntityRegistry` allocations); add `TensorDesignFuzzCoverage.test.cpp`; enroll in `tools/ci/run_nightly_fuzz.py`; verify **Gate 4** (`60 s` local `fuzz_tensor_design_registry` burn, `1,000`-seed `RegistryCommandFuzzer`, `python3 tools/ci/run_nightly_fuzz.py --profile smoke`, `run-clang-tidy`); and sync `TensorDesignBuilder.qmd`, `TensorColumnBuilders.qmd`, `fuzzing.qmd`, and sibling roadmaps (retiring `tensor_design_hardening_and_fuzzing_roadmap.md`).

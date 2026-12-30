/**
 * @file CompiledColumn.hpp
 * @brief Internal compiled column abstraction unifying direct row pipelines, interval gathers, and `[N, K]` tensor blocks
 *
 * Compiles a declarative `ColumnSpec` against a `CompiledRowSource` and `CompileSlotResolver`,
 * performing static `TypeChainResolver` validation, binding `SampleAtTick` targets to resolved
 * `EntityId`s, and evaluating either 1-column scalar outputs (full table or dirty-row entity
 * subset) or `K`-column 2D `TensorData` blocks.
 *
 * @note Internal `TensorDesign` implementation detail; hides concrete column execution variants
 *       from higher-level plan orchestration.
 */
#ifndef NEURALYZER_TENSORDESIGN_DETAIL_COMPILED_COLUMN_HPP
#define NEURALYZER_TENSORDESIGN_DETAIL_COMPILED_COLUMN_HPP

#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "TensorDesign/detail/CompiledRowSource.hpp"
#include "TensorDesign/detail/DesignProvenance.hpp"
#include "TensorDesign/detail/DirtyRowColumnCache.hpp"
#include "TensorDesign/detail/RowSourceExtractor.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TransformsV2/core/PipelineError.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

class IPayloadProvider;
class TensorData;

namespace Neuralyzer::TensorDesign::detail {

using WindowMemoMap = std::unordered_map<std::string, std::vector<ClockTicksInterval>>;

struct ElementBatchColumn {
    Transforms::V2::TransformPipeline pipeline;
    bool step0_takes_entity_id = false;
};

struct CohortScalarColumn {
    Transforms::V2::TransformPipeline pipeline;
};

struct IntervalGatherColumn {
    VersionedEntityId target_vid{};
    std::optional<Transforms::V2::TransformPipeline> window_pipeline{};
    std::string window_cache_key;
    bool step0_takes_entity_id = false;
    bool half_open = false;
    Transforms::V2::TransformPipeline slice_pipeline;
};

struct BulkClockSampleColumn {
    VersionedEntityId target_vid{};
    VersionedEntityId target_clock_vid{};
    Transforms::V2::TransformPipeline pipeline;
};

struct TensorBlockColumn {
    std::optional<VersionedEntityId> external_vid{};
    Transforms::V2::TransformPipeline pipeline;
    std::size_t width = 1U;
};

struct ColumnExternalBinding {
    EntityId container_id{0};
    EntityId clock_id{0};
};

/**
 * @brief Unified compiled column encapsulating scalar and `[N, K]` block evaluation.
 */
class CompiledColumn {
public:
    using PlanVariant = std::variant<
            ElementBatchColumn,
            CohortScalarColumn,
            IntervalGatherColumn,
            BulkClockSampleColumn,
            TensorBlockColumn>;

    CompiledColumn(
            std::string name,
            std::string recipe_signature,
            std::vector<std::string> expanded_names,
            ColumnExternalBinding external_binding,
            PlanVariant plan) noexcept;

    [[nodiscard]] std::string const & name() const noexcept { return _name; }
    [[nodiscard]] std::string const & recipeSignature() const noexcept { return _recipe_signature; }
    [[nodiscard]] std::span<std::string const> expandedNames() const noexcept { return _expanded_names; }
    [[nodiscard]] std::size_t width() const noexcept { return _expanded_names.size(); }
    [[nodiscard]] EntityId externalObservedId() const noexcept { return _external_binding.container_id; }
    [[nodiscard]] bool isBlock() const noexcept;

    [[nodiscard]] bool supportsDirtyRowCache(CompiledRowSource const & row_source) const;
    [[nodiscard]] DirtyRowColumnDeps buildDirtyRowDeps(CompiledRowSource const & row_source) const;

    [[nodiscard]] std::expected<std::shared_ptr<TensorData>, Transforms::V2::PipelineError>
    evaluateBlock(
            CompiledRowSource const & row_source,
            std::size_t expected_rows,
            IPayloadProvider const & payloads,
            PayloadResolutionMode mode) const;

    [[nodiscard]] std::expected<std::vector<float>, Transforms::V2::PipelineError>
    evaluateScalar(
            CompiledRowSource const & row_source,
            ExtractedRowAxis const & rows,
            IPayloadProvider const & payloads,
            PayloadResolutionMode mode,
            WindowMemoMap * win_cache = nullptr) const;

    [[nodiscard]] std::expected<std::vector<float>, Transforms::V2::PipelineError>
    evaluateScalarSubset(
            CompiledRowSource const & row_source,
            std::span<EntityId const> dirty_ids,
            IPayloadProvider const & payloads) const;

private:
    std::string _name;
    std::string _recipe_signature;
    std::vector<std::string> _expanded_names;
    ColumnExternalBinding _external_binding{};
    PlanVariant _plan;
};

struct CompiledColumnResult {
    CompiledColumn column;
    Entity::Lineage::CouplingStencil stencil{Entity::Lineage::PointwiseCoupling{}};
};

/**
 * @brief Compile and statically validate one `ColumnSpec` at @p slot_idx against @p row_source.
 */
[[nodiscard]] std::expected<CompiledColumnResult, Transforms::V2::PipelineError>
compileOneColumn(
        ColumnSpec const & cs,
        std::uint16_t slot_idx,
        bool single_spec,
        CompiledRowSource const & row_source,
        std::size_t num_rows,
        CompileSlotResolver & resolver);

}// namespace Neuralyzer::TensorDesign::detail

#endif// NEURALYZER_TENSORDESIGN_DETAIL_COMPILED_COLUMN_HPP

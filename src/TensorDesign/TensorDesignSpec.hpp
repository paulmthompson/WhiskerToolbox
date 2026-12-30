/**
 * @file TensorDesignSpec.hpp
 * @brief Declarative data structures describing row sources and per-column pipeline recipes for designed tensors
 *
 * Separates input workspace row selection (`RowSourceKind` / `RowSourceSpec`, naming strictly which
 * workspace handle seeds the table's rows plus an optional table-wide `row_pipeline`) from per-column
 * `TransformsV2` `PipelineDescriptor` specifications (`ColumnSpec`). Output `TensorData` row-axis
 * metadata (`RowDescriptor`: `EntityId`, `TimeFrameIndex`, or `Ordinal`) is derived automatically by
 * `CompiledTensorDesignPlan` rather than specified in the input recipe.
 *
 * @note Pure declarative specification DTOs; compilation, validation, and lazy/materialized evaluation
 *       live in `CompiledTensorDesignPlan` and `TensorDesignBuilder`.
 */
#ifndef TENSOR_DESIGN_SPEC_HPP
#define TENSOR_DESIGN_SPEC_HPP

#include "TransformsV2/core/PipelineError.hpp"
#include "TransformsV2/core/TensorColumnBuilders.hpp"
#include "TransformsV2/io/PipelineDescriptor.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Neuralyzer::TensorDesign {

/**
 * @brief Workspace registry source seeding a designed tensor's rows (1-to-1 with the active handle on `RowSourceSpec`).
 */
enum class RowSourceKind : std::uint8_t {
    None = 0,
    DataContainer = 1,///< `DataManager` data object via `RowSourceSpec::data_key`
    TimeFrame = 2,    ///< `DataManager` clock via `RowSourceSpec::time_key` (`0..N-1` frames)
    EntityGroup = 3   ///< `EntityGroupManager` group via `RowSourceSpec::group_id`
};

/**
 * @brief Declarative input row-source selector plus optional table-wide row transform pipeline.
 */
struct RowSourceSpec {
    RowSourceKind kind = RowSourceKind::None;
    std::string data_key;       ///< Active iff `kind == RowSourceKind::DataContainer`
    std::string time_key;       ///< Active iff `kind == RowSourceKind::TimeFrame`
    std::uint64_t group_id = 0U;///< Active iff `kind == RowSourceKind::EntityGroup` (`GroupId::id`)
    /// Optional table-wide transform pipeline applied to the row source before column pipelines run.
    std::optional<Transforms::V2::Examples::PipelineDescriptor> row_pipeline{};
};

/**
 * @brief Single column (or multi-column `[N, K]` block) specification backed by `PipelineDescriptor`s.
 *
 * When `source_key` is empty, `pipeline` executes directly on the table's rows (`RowInputDescriptor`).
 * When `source_key` names an external viewable container, `window_pipeline` optionally maps each row
 * to a physical `ClockTicksInterval` (defaulting to the row's own `ClockTicksInterval`), and `pipeline`
 * executes on each gathered view of `source_key`.
 */
struct ColumnSpec {
    std::string name;
    std::string source_key;
    std::optional<Transforms::V2::Examples::PipelineDescriptor> window_pipeline{};
    bool half_open = false;
    Transforms::V2::Examples::PipelineDescriptor pipeline{};
};

/**
 * @brief Declarative specification for compiling a designed `TensorData` table via `CompiledTensorDesignPlan`.
 */
struct DesignSpec {
    std::string tensor_key;
    std::string output_time_key = "default";
    RowSourceSpec row_source;
    std::vector<ColumnSpec> columns;
};

/**
 * @brief Parse a declarative `DesignSpec` JSON document using `reflect-cpp` (`DefaultIfMissing`).
 */
[[nodiscard]] std::expected<DesignSpec, Transforms::V2::PipelineError>
parseDesignSpecJson(std::string_view json);

/**
 * @brief Serialize a `DesignSpec` into canonical JSON using `reflect-cpp`.
 */
[[nodiscard]] std::string serializeDesignSpecJson(DesignSpec const & spec);

/**
 * @brief Row source type for a tensor design specification.
 */
enum class RowType : std::uint8_t {
    None,
    Interval,
    Timestamp,
    Ordinal,
    DerivedFromSource,
    TimeFrame
};

/**
 * @brief Complete specification for building a lazy-column tensor.
 */
struct TensorDesignSpec {
    /// DataManager key under which the tensor will be stored (optional for build-only)
    std::string tensor_key;

    /// TimeKey used when registering the tensor in DataManager
    std::string output_time_key = "default";

    /// DataManager key for the row source data object
    std::string row_source_key;

    /// DataManager TimeKey for TimeFrame row sources
    std::string row_time_key;

    /// How rows are derived from the row source
    RowType row_type = RowType::None;

    /// Column recipes describing each lazy column
    std::vector<TensorBuilders::ColumnRecipe> columns;
};

}// namespace Neuralyzer::TensorDesign

#endif// TENSOR_DESIGN_SPEC_HPP

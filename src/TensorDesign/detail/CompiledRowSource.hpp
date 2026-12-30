/**
 * @file CompiledRowSource.hpp
 * @brief Internal compiled row-source representation unifying `TimeFrame`, `DataContainer`, and `EntityGroup` sources
 *
 * Encapsulates compile-time validation, `VersionedEntityId` binding, provenance row-mapping and
 * coupling-stencil derivation, and runtime row-axis extraction behind a single `CompiledRowSource`
 * interface so column compilation and table evaluation never dispatch directly over concrete row-source variants.
 *
 * @note Internal `TensorDesign` implementation detail; performs zero `EntityRegistry` mutations.
 */
#ifndef NEURALYZER_TENSORDESIGN_DETAIL_COMPILED_ROW_SOURCE_HPP
#define NEURALYZER_TENSORDESIGN_DETAIL_COMPILED_ROW_SOURCE_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "TensorDesign/detail/DesignProvenance.hpp"
#include "TensorDesign/detail/DirtyRowColumnCache.hpp"
#include "TensorDesign/detail/RowSourceExtractor.hpp"
#include "TransformsV2/core/PipelineError.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"

#include <cstddef>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <typeindex>
#include <variant>
#include <vector>

class EntityGroupManager;
class IPayloadProvider;

namespace Neuralyzer::TensorDesign::detail {

struct TimeFrameRowSource {
    VersionedEntityId clock_vid{};
};

struct DataContainerRowSource {
    VersionedEntityId container_vid{};
    VersionedEntityId clock_vid{};
    std::type_index output_container_type = typeid(void);
    std::optional<Transforms::V2::TransformPipeline> row_pipeline{};
};

struct ContainerCohortRowSource {
    std::vector<VersionedEntityId> member_vids;
    std::shared_ptr<std::vector<EntityId> const> member_ids;
    VersionedEntityId shared_clock_vid{};
};

struct ElementGroupRowSource {
    EntityKind kind = EntityKind::PointEntity;
    std::shared_ptr<std::vector<EntityId> const> member_ids;
    std::vector<VersionedEntityId> owner_vids;
};

/**
 * @brief Unified compiled row-source abstraction hiding concrete row-source variants from callers.
 */
class CompiledRowSource {
public:
    using Variant = std::variant<
            TimeFrameRowSource,
            DataContainerRowSource,
            ContainerCohortRowSource,
            ElementGroupRowSource>;

    CompiledRowSource() = default;
    explicit CompiledRowSource(Variant source, Transforms::V2::RowInputDescriptor input_desc) noexcept;

    [[nodiscard]] Transforms::V2::RowInputDescriptor const & inputDescriptor() const noexcept {
        return _input_desc;
    }

    [[nodiscard]] bool isContainerCohort() const noexcept;
    [[nodiscard]] bool hasRowPipeline() const noexcept;
    [[nodiscard]] std::span<VersionedEntityId const> cohortMemberVids() const noexcept;
    [[nodiscard]] DataContainerRowSource const * asDataContainer() const noexcept;

    [[nodiscard]] std::expected<ExtractedRowAxis, Transforms::V2::PipelineError>
    extractRows(IPayloadProvider const & payloads, PayloadResolutionMode mode) const;

    [[nodiscard]] std::expected<DataTypeVariant, Transforms::V2::PipelineError>
    evaluateContainerPayload(IPayloadProvider const & payloads, PayloadResolutionMode mode) const;

    [[nodiscard]] std::vector<EntityId> collectObservedEntities(EntityId external_id) const;
    void populateDirtyRowDeps(DirtyRowColumnDeps & deps) const;

private:
    Variant _source{TimeFrameRowSource{}};
    Transforms::V2::RowInputDescriptor _input_desc{};
};

/**
 * @brief Compile-time bundle returned when compiling a `RowSourceSpec`.
 */
struct CompiledRowSourceBundle {
    CompiledRowSource source;
    std::size_t num_rows = 0U;
    Entity::Lineage::MappingDescriptor row_mapping{Entity::Lineage::AffineBijection1To1{}};
    Entity::Lineage::CouplingStencil row_stencil{Entity::Lineage::PointwiseCoupling{}};
};

/**
 * @brief Validate that @p rs selects exactly one active handle matching `rs.kind` and respects
 *        `row_pipeline` domain constraints.
 */
[[nodiscard]] std::expected<void, Transforms::V2::PipelineError>
validateRowSourceSpec(RowSourceSpec const & rs);

/**
 * @brief Compile @p rs against @p resolver and optional @p groups.
 */
[[nodiscard]] std::expected<CompiledRowSourceBundle, Transforms::V2::PipelineError>
compileRowSource(
        RowSourceSpec const & rs,
        EntityGroupManager const * groups,
        CompileSlotResolver & resolver);

}// namespace Neuralyzer::TensorDesign::detail

#endif// NEURALYZER_TENSORDESIGN_DETAIL_COMPILED_ROW_SOURCE_HPP

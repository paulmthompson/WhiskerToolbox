/**
 * @file DesignProvenance.hpp
 * @brief Internal payload-resolution mode, provenance metadata, and compile-time `OpInputEdge` slot resolver
 *
 * Centralizes `VersionedEntityId` container and clock lookup across live workspace evaluation
 * (`PayloadResolutionMode::LiveLatest`) and pinned provenance replay
 * (`PayloadResolutionMode::PinnedRevision`), records slot-indexed `OpInputEdge`s during compilation,
 * and stores the resolved provenance metadata required to wire lazy column observers or commit
 * `"TensorDesign"` `OpNode`s.
 *
 * @note Internal `TensorDesign` implementation detail; not part of the public `TensorDesign` API.
 */
#ifndef NEURALYZER_TENSORDESIGN_DETAIL_DESIGN_PROVENANCE_HPP
#define NEURALYZER_TENSORDESIGN_DETAIL_DESIGN_PROVENANCE_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "TransformsV2/core/ComputeContext.hpp"
#include "TransformsV2/core/PipelineError.hpp"

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

class EntityRegistry;
class IPayloadProvider;
class TimeFrame;

namespace Neuralyzer::TensorDesign::detail {

/**
 * @brief Selects whether container and clock lookups prefer current live workspace state or
 *        exact pinned `VersionedEntityId` revisions first.
 */
enum class PayloadResolutionMode : std::uint8_t {
    LiveLatest = 0,   ///< Always read latest container/clock revision (`DataManager` execution)
    PinnedRevision = 1///< Prefer exact `(EntityId, version)` revision before falling back to latest (`OverlayPayloadProvider` replay)
};

/**
 * @brief Provenance input edges, per-column observer targets, row mapping, and temporal coupling
 *        envelope resolved during design compilation.
 */
struct ResolvedTensorDesignProvenance {
    std::vector<Entity::Lineage::OpInputEdge> input_edges;
    std::vector<std::vector<EntityId>> per_column_observed_entities;
    Entity::Lineage::MappingDescriptor row_mapping{Entity::Lineage::PiecewiseRunMap{}};
    Entity::Lineage::CouplingStencil composed_stencil{Entity::Lineage::PointwiseCoupling{}};
    std::uint16_t mapping_input_slot = 0U;
};

/**
 * @brief Construct a `PipelineError` unexpected return value.
 */
[[nodiscard]] std::unexpected<Transforms::V2::PipelineError> makeDesignError(
        Transforms::V2::PipelineErrorCode code,
        std::string message,
        std::string operation_name = {});

/**
 * @brief Resolve a container payload from @p payloads according to @p mode.
 */
[[nodiscard]] std::optional<DataTypeVariant> resolveDesignPayload(
        IPayloadProvider const & payloads,
        VersionedEntityId vid,
        PayloadResolutionMode mode);

/**
 * @brief Resolve a `TimeFrame` clock from @p payloads according to @p mode.
 */
[[nodiscard]] std::shared_ptr<TimeFrame> resolveDesignClock(
        IPayloadProvider const & payloads,
        VersionedEntityId vid,
        PayloadResolutionMode mode);

/**
 * @brief Build a read-only `Transforms::V2::ComputeContext` bound to @p payloads and its `EntityRegistry`.
 */
[[nodiscard]] Transforms::V2::ComputeContext makeDesignComputeContext(
        IPayloadProvider const & payloads) noexcept;

/**
 * @brief Materialized container payload paired with its resolved container and clock `VersionedEntityId`s.
 */
struct ResolvedContainerSlot {
    DataTypeVariant payload;
    VersionedEntityId container_vid{};
    VersionedEntityId clock_vid{};
};

/**
 * @brief Resolves workspace keys or pinned `OpInputEdge` slots and records provenance edges during compilation.
 */
struct CompileSlotResolver {
    IPayloadProvider const & payloads;
    EntityRegistry const & registry;
    std::span<Entity::Lineage::OpInputEdge const> slot_edges;
    PayloadResolutionMode mode = PayloadResolutionMode::LiveLatest;
    std::vector<Entity::Lineage::OpInputEdge> & out_edges;
    std::unordered_set<EntityId> recorded_clocks{};

    [[nodiscard]] std::optional<VersionedEntityId> findEdge(
            std::uint16_t slot,
            Entity::Lineage::OpInputKind kind) const;

    [[nodiscard]] VersionedEntityId findOrCurrentContainerVid(
            std::uint16_t slot,
            EntityId cid) const;

    [[nodiscard]] VersionedEntityId clockForContainer(EntityId cid) const;

    void recordContainerEdge(std::uint16_t slot, VersionedEntityId vid);
    void recordClockEdge(std::uint16_t slot, VersionedEntityId clk_vid);

    [[nodiscard]] std::optional<ResolvedContainerSlot> resolveContainer(
            std::uint16_t slot,
            std::string_view key,
            EntityId fallback_id = EntityId{0}) const;

    void recordResolvedContainer(std::uint16_t slot, ResolvedContainerSlot const & rc);
};

}// namespace Neuralyzer::TensorDesign::detail

#endif// NEURALYZER_TENSORDESIGN_DETAIL_DESIGN_PROVENANCE_HPP

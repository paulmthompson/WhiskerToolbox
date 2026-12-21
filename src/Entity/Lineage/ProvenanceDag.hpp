/**
 * @file ProvenanceDag.hpp
 * @brief Versioned bipartite provenance graph records, root origin anchors, and deterministic Merkle hashing
 * @ingroup Entity
 *
 * Models how derived containers and clocks are produced from upstream versioned inputs without
 * duplicating element payloads or mutating historical revisions. Each operation node (`OpNode`)
 * connects versioned input handles (`OpInputEdge` with semantic `OpInputRole` and positional
 * `input_slot_idx`) to versioned output handles (`OpOutputEdge` pairing compact flat-index
 * `MappingDescriptor`s with temporal `CouplingStencil`s) and carries a 64-bit `merkle_hash`
 * chained across upstream revision hashes and serialized step parameter recipes.
 *
 * @note Owns purely declarative provenance records and deterministic hash composition; operation
 *       execution, container payload storage, and session catalog synchronization belong to their
 *       respective callers and `EntityRegistry`.
 */
#ifndef NEURALYZER_ENTITY_LINEAGE_PROVENANCE_DAG_HPP
#define NEURALYZER_ENTITY_LINEAGE_PROVENANCE_DAG_HPP

#include "Entity/EntityTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Neuralyzer::Entity::Lineage {

/**
 * @brief 1-based identifier of an `OpNode` stored in `EntityRegistry` (`0` = root / no producer).
 */
using OpNodeId = std::uint32_t;

/**
 * @brief Sentinel for `OpOutputEdge::mapping_input_slot` indicating that the output edge's
 *        `MappingDescriptor` applies to every element-bearing container input edge.
 */
inline constexpr std::uint16_t kAllElementInputSlots = 0xFFFFU;

/**
 * @brief Semantic role played by an upstream input edge feeding an `OpNode`.
 */
enum class OpInputRole : std::uint8_t {
    PrimarySignal = 0,      ///< Primary element or sample container transformed by the operation
    SecondarySignal = 1,    ///< Auxiliary element or covariate container read alongside primary input
    RowGateSource = 2,      ///< Discrete event or interval container defining output row membership
    AlignmentTriggers = 3,  ///< Trigger container defining alignment anchor timestamps
    TimeFrameClock = 4,     ///< Source or target `TimeFrameEntity` coordinate clock
    ConditionFactorGroup = 5///< Encoded `(ConditionFactorId, edit_version)` partition dependency
};

/**
 * @brief Canonical array of all `OpInputRole` enumerators.
 */
inline constexpr std::array<OpInputRole, 6> kAllOpInputRoles{
        OpInputRole::PrimarySignal,
        OpInputRole::SecondarySignal,
        OpInputRole::RowGateSource,
        OpInputRole::AlignmentTriggers,
        OpInputRole::TimeFrameClock,
        OpInputRole::ConditionFactorGroup};

/**
 * @brief Convert an `OpInputRole` enumerator to its canonical string name.
 */
[[nodiscard]] constexpr std::string_view opInputRoleToString(OpInputRole role) noexcept {
    switch (role) {
        case OpInputRole::PrimarySignal:
            return "PrimarySignal";
        case OpInputRole::SecondarySignal:
            return "SecondarySignal";
        case OpInputRole::RowGateSource:
            return "RowGateSource";
        case OpInputRole::AlignmentTriggers:
            return "AlignmentTriggers";
        case OpInputRole::TimeFrameClock:
            return "TimeFrameClock";
        case OpInputRole::ConditionFactorGroup:
            return "ConditionFactorGroup";
    }
    return "UnknownOpInputRole";
}

/**
 * @brief Parse a canonical `OpInputRole` string name back into an `OpInputRole` enumerator.
 */
[[nodiscard]] constexpr std::optional<OpInputRole> opInputRoleFromString(
        std::string_view str) noexcept {
    for (OpInputRole const role: kAllOpInputRoles) {
        if (opInputRoleToString(role) == str) {
            return role;
        }
    }
    return std::nullopt;
}

/**
 * @brief Return true if @p role identifies an element- or sample-bearing data container edge
 *        (as opposed to a `TimeFrameClock` or `ConditionFactorGroup` metadata dependency).
 */
[[nodiscard]] constexpr bool isDataContainerInputRole(OpInputRole role) noexcept {
    switch (role) {
        case OpInputRole::PrimarySignal:
        case OpInputRole::SecondarySignal:
        case OpInputRole::RowGateSource:
        case OpInputRole::AlignmentTriggers:
            return true;
        case OpInputRole::TimeFrameClock:
        case OpInputRole::ConditionFactorGroup:
            return false;
    }
    return false;
}

/**
 * @brief Encode a `(ConditionFactorId, factor_edit_version)` pair as a `VersionedEntityId`
 *        for an `OpInputEdge` with `OpInputRole::ConditionFactorGroup`.
 */
[[nodiscard]] constexpr VersionedEntityId encodeConditionFactorEdgeSource(
        ConditionFactorId factor_id,
        std::uint32_t factor_edit_version) noexcept {
    return VersionedEntityId{.id = EntityId{factor_id.id}, .version = factor_edit_version};
}

/**
 * @brief Directed edge from a versioned upstream container, clock, or condition factor into an `OpNode`.
 */
struct OpInputEdge {
    VersionedEntityId source{};
    OpInputRole role{OpInputRole::PrimarySignal};
    std::uint16_t input_slot_idx{0};///< `0` = primary input slot; `1..k` = secondary/column slot

    [[nodiscard]] constexpr bool operator==(OpInputEdge const &) const noexcept = default;
};

/**
 * @brief Directed edge from an `OpNode` to a produced `(ContainerEntity / TimeFrameEntity, edit_version)`.
 */
struct OpOutputEdge {
    VersionedEntityId target{};
    MappingDescriptor mapping{AffineBijection1To1{}};
    CouplingStencil stencil{PointwiseCoupling{}};
    std::uint16_t mapping_input_slot{kAllElementInputSlots};
};

/**
 * @brief Reproducible step recipe recorded inside an `OpNode` (1 entry for single operations;
 *        multiple entries for fused multi-step elementwise segments).
 */
struct StepRecipe {
    std::string operation_name;///< Canonical identifier of the applied operation
    std::string params_json;   ///< Serialized JSON configuration for deterministic replay

    [[nodiscard]] bool operator==(StepRecipe const &) const noexcept = default;
};

/**
 * @brief Bipartite operation node linking upstream `VersionedEntityId` inputs to produced outputs.
 */
struct OpNode {
    OpNodeId op_id{0};
    std::vector<OpInputEdge> inputs;
    std::vector<OpOutputEdge> outputs;
    std::vector<StepRecipe> steps;
    std::uint64_t merkle_hash{0};
};

/**
 * @brief Disk-backed root origin record attached to a `ContainerEntity` or `TimeFrameEntity`
 *        with `ContainerOrigin::LoadedFromFile`.
 */
struct FileOriginRecord {
    std::string filepath;
    std::string format;
    std::string data_type;
    std::string load_params_json;

    [[nodiscard]] bool operator==(FileOriginRecord const &) const noexcept = default;
};

/**
 * @brief Deterministic generator recipe attached to a `ContainerEntity` or `TimeFrameEntity`
 *        with `ContainerOrigin::Synthesized`.
 */
struct GeneratorRecipeRecord {
    std::string generator_name;
    std::string output_type;
    std::string params_json;

    [[nodiscard]] bool operator==(GeneratorRecipeRecord const &) const noexcept = default;
};

/**
 * @brief Compute a deterministic 64-bit baseline Merkle hash for an unanchored manual revision.
 */
[[nodiscard]] std::uint64_t computeBaselineRevisionMerkleHash(
        VersionedEntityId entity) noexcept;

/**
 * @brief Compute a deterministic 64-bit Merkle hash for a file-backed root anchor revision.
 */
[[nodiscard]] std::uint64_t computeFileOriginMerkleHash(
        VersionedEntityId entity,
        FileOriginRecord const & origin) noexcept;

/**
 * @brief Compute a deterministic 64-bit Merkle hash for a synthesized root anchor revision.
 */
[[nodiscard]] std::uint64_t computeGeneratorRecipeMerkleHash(
        VersionedEntityId entity,
        GeneratorRecipeRecord const & recipe) noexcept;

/**
 * @brief Compute a deterministic 64-bit Merkle hash chaining upstream input Merkle hashes,
 *        input roles/slots, ordered `StepRecipe`s, output index mappings, and coupling stencils.
 *
 * @pre input_merkle_hashes.size() == node.inputs.size()
 */
[[nodiscard]] std::uint64_t computeOpNodeMerkleHash(
        OpNode const & node,
        std::span<std::uint64_t const> input_merkle_hashes) noexcept;

}// namespace Neuralyzer::Entity::Lineage

#endif// NEURALYZER_ENTITY_LINEAGE_PROVENANCE_DAG_HPP

/**
 * @file IdentityContract.hpp
 * @brief Declarative identity and ownership contract categories (Buckets 0-6) for DataObjects,
 *        ICommands, and TransformsV2 algorithms.
 *
 * Promoted from ShadowOracle v2 in Phase S3 so CommandInfo and TransformMetadata can declare
 * their compile-time / registration-time identity guarantees in production headers with zero
 * test-harness dependencies.
 *
 * @see commands::CommandContractSpec
 * @see Neuralyzer::Entity::validateEntityInvariants
 */
#ifndef NEURALYZER_ENTITY_IDENTITY_CONTRACT_HPP
#define NEURALYZER_ENTITY_IDENTITY_CONTRACT_HPP

#include <cstdint>
#include <string_view>

namespace Neuralyzer::Entity {

/**
 * @brief Declarative identity/ownership contract category for an operation.
 */
enum class IdentityContract : std::uint8_t {
    IdentityInvariant = 0,     ///< Read queries, CoW views, exporters, RenameData, RenameTimeFrame
    InPlaceValueMutation = 1,  ///< Mutable geometry handles, SetTimeFrame, ChangeImageSize, Mode 2 1:1 in-place transforms
    PureMint = 2,              ///< addAtTime, addEvent, LoadData (new), SynthesizeData (new), CopyByTimeRange
    MonotonicTombstone = 3,    ///< clearByEntityIds, clearAtTime, DeleteByEntityIds, DeleteData
    PartitionTransfer = 4,     ///< moveByEntityIds(A -> B), MoveByEntityIds(A -> B), MoveByTimeRange(A -> B)
    CoalesceOrBranch = 5,      ///< Overlapping interval coalescing, 1:k split/merge in place, single-frame pipeline merge
    DerivedTransformMapping = 6///< Out-of-place TransformsV2 pipelines, Mode 3 WholesaleReplacement, & TensorDesignBuilder
};

/**
 * @brief Return the canonical enum identifier string for @p contract.
 */
[[nodiscard]] constexpr std::string_view identityContractName(IdentityContract contract) noexcept {
    switch (contract) {
        case IdentityContract::IdentityInvariant:
            return "IdentityInvariant";
        case IdentityContract::InPlaceValueMutation:
            return "InPlaceValueMutation";
        case IdentityContract::PureMint:
            return "PureMint";
        case IdentityContract::MonotonicTombstone:
            return "MonotonicTombstone";
        case IdentityContract::PartitionTransfer:
            return "PartitionTransfer";
        case IdentityContract::CoalesceOrBranch:
            return "CoalesceOrBranch";
        case IdentityContract::DerivedTransformMapping:
            return "DerivedTransformMapping";
    }
    return "UnknownIdentityContract";
}

}// namespace Neuralyzer::Entity

#endif// NEURALYZER_ENTITY_IDENTITY_CONTRACT_HPP

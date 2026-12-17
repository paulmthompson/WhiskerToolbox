/**
 * @file MethodTableHelpers.hpp
 * @brief Shared ContractTargetScope builders and live-ID accessors for per-DataObject method tables
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_METHOD_TABLES_HELPERS_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_METHOD_TABLES_HELPERS_HPP

#include "Entity/EntityId.hpp"
#include "oracle_v2/DataObjectMethodTable.hpp"

#include <span>
#include <string>
#include <utility>

namespace Neuralyzer::Entity::OracleV2::MethodTables {

/**
 * @brief Return a zero-copy span of sorted live `EntityId`s currently owned by @p key in @p session.
 */
[[nodiscard]] inline std::span<EntityId const> currentContainerIds(
        MethodFuzzSession const & session,
        std::string const & key) noexcept {
    auto const it = session.current_snapshot.containers_by_key.find(key);
    return it != session.current_snapshot.containers_by_key.end()
                   ? std::span<EntityId const>{it->second.sorted_unique_ids}
                   : std::span<EntityId const>{};
}

/**
 * @brief Build a read-only `ContractTargetScope` (`IdentityInvariant` Bucket 0).
 */
[[nodiscard]] inline ContractTargetScope makeReadOnlyScope() {
    ContractTargetScope s;
    s.check_registry_local_index = true;
    return s;
}

/**
 * @brief Build a single-container mutator `ContractTargetScope`.
 */
[[nodiscard]] inline ContractTargetScope makeTargetScope(
        std::string key,
        bool require_ver_inc = false) {
    ContractTargetScope s;
    s.primary_key = std::move(key);
    s.require_version_increment = require_ver_inc;
    s.check_registry_local_index = true;
    return s;
}

/**
 * @brief Build a cross-container `copyByEntityIds` `ContractTargetScope` (`dst_key` mints, `src_key` unchanged).
 */
[[nodiscard]] inline ContractTargetScope makeCopyScope(
        std::string dst_key,// NOLINT(bugprone-easily-swappable-parameters)
        std::string src_key) {
    ContractTargetScope s;
    s.primary_key = std::move(dst_key);
    s.secondary_key = std::move(src_key);
    s.check_registry_local_index = true;
    return s;
}

/**
 * @brief Build a cross-container `moveByEntityIds` `ContractTargetScope` (`src_key -> dst_key` transfer).
 */
[[nodiscard]] inline ContractTargetScope makeTransferScope(
        std::string src_key,// NOLINT(bugprone-easily-swappable-parameters)
        std::string dst_key) {
    ContractTargetScope s;
    s.primary_key = std::move(src_key);
    s.secondary_key = std::move(dst_key);
    s.check_registry_local_index = true;
    return s;
}

}// namespace Neuralyzer::Entity::OracleV2::MethodTables

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_METHOD_TABLES_HELPERS_HPP

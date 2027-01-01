/**
 * @file MethodTableHelpers.hpp
 * @brief Shared live-ID accessor for per-DataObject method tables
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_METHOD_TABLES_HELPERS_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_METHOD_TABLES_HELPERS_HPP

#include "Entity/EntityId.hpp"
#include "oracle_v2/DataObjectMethodTable.hpp"

#include <span>
#include <string>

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

}// namespace Neuralyzer::Entity::OracleV2::MethodTables

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_METHOD_TABLES_HELPERS_HPP

/**
 * @file EntityInvariantChecker.hpp
 * @brief Diagnostic invariant verification between DataManager containers and EntityRegistry
 * @ingroup DataManager
 *
 * Provides structural bijection and coherence checks verifying that owning
 * DataObjects hosted in a DataManager stay synchronized with the session
 * EntityRegistry (uniqueness, single ownership, reverse-index round-trips,
 * liveness, and within-frame local_index coherence).
 */
#ifndef NEURALYZER_DATAMANAGER_ENTITY_INVARIANT_CHECKER_HPP
#define NEURALYZER_DATAMANAGER_ENTITY_INVARIANT_CHECKER_HPP

#include "Entity/EntityId.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

class DataManager;

namespace Neuralyzer::Entity {

/**
 * @brief Configurable toggles controlling which entity invariants are checked.
 */
struct EntityInvariantOptions {
    /// Every stored EntityId in an owning container is non-zero and present in EntityRegistry::get().
    bool check_registered_nonzero{true};

    /// No EntityId appears twice in the same owning container or across two distinct owning containers.
    bool check_unique_single_owner{true};

    /// Container reverse-index lookups (getDataByEntityId / getTimeByEntityId / getIntervalByEntityId) round-trip.
    bool check_container_lookup_roundtrip{true};

    /// Every stored EntityId has EntityRegistry::isAlive(id) == true and matching data_key / kind / time_value.
    bool check_registry_liveness_and_owner{true};

    /// Every stored EntityId's descriptor local_index matches its current within-time ordinal (or v1 interval end).
    bool check_local_index_coherence{true};

    /// Also enforce local_index == 0 on DigitalEventSeries (false only when testing legacy v1 addEvent size()-indexing).
    bool check_event_local_index_zero{true};

    /// Known tombstoned EntityIds that must have isAlive(id) == false and appear in zero owning containers.
    std::span<EntityId const> expected_deleted_ids{};
};

/**
 * @brief Result report returned by validateEntityInvariants().
 */
struct EntityInvariantReport {
    std::vector<std::string> violations;
    std::size_t owning_containers_checked{0};
    std::size_t live_elements_checked{0};

    [[nodiscard]] bool ok() const noexcept {
        return violations.empty();
    }
};

/**
 * @brief Validate synchronization invariants between owning DataManager containers and EntityRegistry.
 *
 * Read-only Copy-on-Write views and lazy containers are skipped for single-owner uniqueness
 * checks because views intentionally borrow their parent's EntityIds.
 *
 * @param dm DataManager whose hosted containers and EntityRegistry will be audited.
 * @param options Optional toggles selecting which invariant tiers to enforce.
 * @return EntityInvariantReport listing all detected violations (empty when valid).
 *
 * @post Neither @p dm nor its EntityRegistry is mutated.
 */
[[nodiscard]] EntityInvariantReport validateEntityInvariants(
        DataManager & dm,
        EntityInvariantOptions const & options = {});

}// namespace Neuralyzer::Entity

#endif// NEURALYZER_DATAMANAGER_ENTITY_INVARIANT_CHECKER_HPP

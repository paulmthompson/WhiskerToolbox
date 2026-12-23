/**
 * @file UncertaintyStore.hpp
 * @brief External version-keyed sidecar store associating propagated uncertainty with container revisions.
 *
 * Keeps uncertainty state strictly outside core data objects by keying entries on exact
 * `(VersionedEntityId, source_label)` pairs. Because keys use immutable `EntityId` and monotonic
 * `edit_version`, stored uncertainty survives logical container renames and automatically stops
 * matching when the underlying container is mutated to a newer revision.
 *
 * @note Owns only in-memory sidecar lookup and staleness pruning; does not perform propagation,
 *       register observers, or serialize to disk. Non-thread-safe: synchronize externally if shared
 *       across threads.
 */

#ifndef NEURALYZER_DIAGNOSTICS_UNCERTAINTY_UNCERTAINTY_STORE_HPP
#define NEURALYZER_DIAGNOSTICS_UNCERTAINTY_UNCERTAINTY_STORE_HPP

#include "Diagnostics/Contracts/PropagatedUncertainty.hpp"
#include "Entity/EntityTypes.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Neuralyzer::Diagnostics {

/**
 * @brief Composite lookup key pairing a container revision with an uncertainty source label.
 */
struct UncertaintyKey {
    VersionedEntityId target{};///< Exact container EntityId and edit_version
    std::string source_label;  ///< Distinguishes independent uncertainty budgets on the same target

    bool operator==(UncertaintyKey const &) const = default;
};

/**
 * @brief Hash functor for `UncertaintyKey`.
 */
struct UncertaintyKeyHash {
    [[nodiscard]] std::size_t operator()(UncertaintyKey const & key) const noexcept {
        std::size_t const h1 = std::hash<VersionedEntityId>{}(key.target);
        std::size_t const h2 = std::hash<std::string>{}(key.source_label);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6U) + (h1 >> 2U));
    }
};

/**
 * @brief External sidecar mapping `(VersionedEntityId, source_label)` to `PropagatedUncertainty`.
 */
class UncertaintyStore {
public:
    /**
     * @brief Insert or overwrite an uncertainty entry for an exact container revision and label.
     *
     * @param target Target container identity and exact edit_version.
     * @param source_label Non-empty label distinguishing this uncertainty budget (e.g., `"ensemble"`).
     * @param uncertainty Propagated uncertainty payload.
     * @return true if stored, false if `target` is invalid (`!target.isValid()`), `source_label` is
     *         empty, or `!isValid(uncertainty)`.
     */
    bool put(VersionedEntityId target,
             std::string source_label,
             PropagatedUncertainty uncertainty);

    /**
     * @brief Retrieve an entry matching the exact `(target.id, target.version, source_label)`.
     *
     * Automatically returns `std::nullopt` if the container's `edit_version` has advanced beyond
     * the version recorded when the entry was stored.
     */
    [[nodiscard]] std::optional<PropagatedUncertainty> get(
            VersionedEntityId target,
            std::string_view source_label) const;

    /**
     * @brief List all uncertainty entries attached to an exact container revision, sorted by label.
     */
    [[nodiscard]] std::vector<std::pair<std::string, PropagatedUncertainty>> listFor(
            VersionedEntityId target) const;

    /**
     * @brief Remove all entries for @p container_id whose stored version differs from @p current_version.
     *
     * @return Number of stale entries removed.
     */
    std::size_t pruneStale(EntityId container_id, std::uint32_t current_version);

    /**
     * @brief Remove all entries for @p container_id across all versions.
     *
     * @return Number of entries removed.
     */
    std::size_t eraseContainer(EntityId container_id);

    /**
     * @brief Remove all entries from the store.
     */
    void clear() noexcept;

    /**
     * @brief Total number of stored entries.
     */
    [[nodiscard]] std::size_t size() const noexcept;

    /**
     * @brief Whether the store contains zero entries.
     */
    [[nodiscard]] bool empty() const noexcept;

private:
    std::unordered_map<UncertaintyKey, PropagatedUncertainty, UncertaintyKeyHash> _entries;
};

}// namespace Neuralyzer::Diagnostics

#endif// NEURALYZER_DIAGNOSTICS_UNCERTAINTY_UNCERTAINTY_STORE_HPP

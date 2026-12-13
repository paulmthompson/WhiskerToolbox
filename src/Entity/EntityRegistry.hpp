/**
 * @file EntityRegistry.hpp
 * @brief Thread-safe registry for session-scoped entity identifiers
 * @ingroup Entity
 *
 * Provides deterministic, session-local mapping between (data_key, kind, time, local_index)
 * tuples and opaque EntityId values. All operations are thread-safe.
 */
#ifndef ENTITYREGISTRY_HPP
#define ENTITYREGISTRY_HPP

#include "Entity/EntityTypes.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>

/**
 * @brief Central registry of session-scoped entity identifiers.
 *
 * @details Provides deterministic, session-local mapping between
 * (data_key, kind, time, local_index) tuples and opaque EntityId values.
 * Thread-safe for concurrent access.
 */
class EntityRegistry {
public:
    /**
     * @brief Get or create an EntityId for the tuple.
     *
     * @param data_key Logical key for the data object (opaque; empty allowed)
     * @param kind Entity kind (Point, Line, Event, Interval, Mask, TimeEntity)
     * @param time TimeFrameIndex for the entity
     * @param local_index Stable 0-based index within that time. For IntervalEntity,
     *                    this is the interval end time (not a storage index).
     * @return EntityId for the tuple; same tuple always returns the same id
     *
     * @pre local_index >= 0 (enforcement: assert)
     * @note Thread-safe
     */
    [[nodiscard]] EntityId ensureId(std::string const & data_key,
                                    EntityKind kind,
                                    TimeFrameIndex const & time,
                                    int local_index);

    /**
     * @brief Lookup descriptor for an EntityId.
     *
     * @param id EntityId to look up (e.g. from ensureId or from group/lineage).
     * @return EntityDescriptor if the id was ever produced by ensureId on this registry,
     *         otherwise std::nullopt. No preconditions on id; unknown ids return nullopt.
     * @note Thread-safe
     */
    [[nodiscard]] std::optional<EntityDescriptor> get(EntityId id) const;

    /**
     * @brief Rebind an existing EntityId to a new (time, local_index) tuple.
     *
     * Updates both lookup maps so ensureId on the new tuple returns the same id.
     * Used when interval bounds change but the logical entity identity is preserved.
     *
     * @param id EntityId previously allocated by ensureId on this registry
     * @param time New TimeFrameIndex for the entity
     * @param local_index New local_index (interval end for IntervalEntity)
     *
     * @pre local_index >= 0 (enforcement: assert)
     * @pre id was previously registered via ensureId
     * @note Thread-safe; no-op if id is unknown
     */
    void rebindKey(EntityId id, TimeFrameIndex const & time, int local_index);

    /**
     * @brief Rebind an existing EntityId to a new owning data_key.
     *
     * Updates both lookup maps so `get(id)->data_key` reflects the new owner and
     * `ensureId(new_data_key, ...)` resolves to the same id. Used when an entity
     * is moved between DataObjects via `moveByEntityIds()`.
     *
     * @param id EntityId previously allocated by ensureId on this registry
     * @param new_data_key New logical DataManager key for the entity
     * @note Thread-safe; no-op if id is unknown or already bound to new_data_key
     */
    void rebindDataKey(EntityId id, std::string const & new_data_key);

    /**
     * @brief Tombstone an EntityId as deleted while preserving its historical descriptor.
     *
     * Marks @p id as no longer alive (`isAlive(id) == false`) and removes its tuple
     * mapping from `m_tuple_to_id` so recreating an entity at the same
     * `(data_key, kind, time, local_index)` allocates a fresh EntityId rather than
     * resurrecting the deleted one. `get(id)` continues to return the historical
     * EntityDescriptor for lineage and audit inspection.
     *
     * @param id EntityId to mark deleted
     * @note Thread-safe; idempotent and no-op if id is unknown
     */
    void markDeleted(EntityId id);

    /**
     * @brief Check whether an EntityId is currently registered and not deleted.
     *
     * @param id EntityId to query
     * @return true iff @p id was registered via ensureId on this registry and has not
     *         been tombstoned by markDeleted()
     * @note Thread-safe
     */
    [[nodiscard]] bool isAlive(EntityId id) const;

    /**
     * @brief Clear all registered entities (session reset).
     * @note Thread-safe
     */
    void clear();

private:
    mutable std::mutex m_mutex;// Protects all member variables
    std::unordered_map<EntityTupleKey, EntityId, EntityTupleKeyHash> m_tuple_to_id;
    std::unordered_map<EntityId, EntityDescriptor> m_id_to_descriptor;
    std::unordered_set<EntityId> m_deleted_ids;
    EntityId m_next_id{1};// Start from 1 since 0 is used as sentinel "no entity" value
};

#endif// ENTITYREGISTRY_HPP

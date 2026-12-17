/**
 * @file EntityTypes.hpp
 * @brief Core type definitions for the Entity identification system
 * @ingroup Entity
 *
 * This header defines the fundamental types used throughout the Entity library:
 * - EntityId: Opaque identifier for discrete elements, frames, containers, and clocks
 * - VersionedEntityId: Pair of EntityId and 32-bit edit_version for provenance DAG edges
 * - EntityKind: Classification of entity types (elements, TimeEntity, ContainerEntity, TimeFrameEntity)
 * - EntityDescriptor: Full metadata for an entity
 * - EntityTupleKey: Composite key for entity registry lookups
 * - DataEntry: Template wrapper pairing data with EntityId
 */
#ifndef ENTITYTYPES_HPP
#define ENTITYTYPES_HPP

#include "EntityId.hpp"// EntityId definition

#include <compare>
#include <cstdint>
#include <functional>// std::hash
#include <string>
#include <string_view>
#include <utility>// std::forward

/**
 * @brief Pair of session EntityId and monotonic 32-bit edit_version for provenance DAG edges
 *        and staleness-checked handles.
 */
struct VersionedEntityId {
    EntityId id{0};
    std::uint32_t version{0};

    [[nodiscard]] constexpr bool isValid() const noexcept {
        return id.isValid();
    }

    [[nodiscard]] constexpr bool operator==(VersionedEntityId const &) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(VersionedEntityId const &) const noexcept = default;
};

/**
 * @brief Hash function specializations for EntityId and VersionedEntityId in unordered containers.
 */
namespace std {
template<>
struct hash<EntityId> {
    std::size_t operator()(EntityId const & e) const noexcept {
        return std::hash<std::uint64_t>{}(e.id);
    }
};

template<>
struct hash<VersionedEntityId> {
    std::size_t operator()(VersionedEntityId const & v) const noexcept {
        std::size_t const h1 = std::hash<std::uint64_t>{}(v.id.id);
        std::size_t const h2 = std::hash<std::uint32_t>{}(v.version);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6U) + (h1 >> 2U));
    }
};
}// namespace std

/**
 * @brief Kinds of entities that can be identified by an EntityId.
 */
enum class EntityKind : std::uint8_t {
    PointEntity = 0,    ///< A single 2D point element inside a PointData container
    LineEntity = 1,     ///< A single 2D polyline element inside a LineData container
    EventEntity = 2,    ///< A single discrete timestamp inside a DigitalEventSeries container
    IntervalEntity = 3, ///< A single [start, end] interval inside a DigitalIntervalSeries container
    MaskEntity = 4,     ///< A single 2D pixel mask inside a MaskData container
    TimeEntity = 5,     ///< A single time point within a specific TimeFrame (clock)
    ContainerEntity = 6,///< A DataObject container (Point, Line, Mask, Event, Interval, Analog, Tensor, Media)
    TimeFrameEntity = 7 ///< A TimeFrame temporal coordinate clock
};

/**
 * @brief Convert an EntityKind enumerator to its canonical debug/serialization string name.
 */
[[nodiscard]] constexpr std::string_view entityKindToString(EntityKind kind) noexcept {
    switch (kind) {
        case EntityKind::PointEntity:
            return "PointEntity";
        case EntityKind::LineEntity:
            return "LineEntity";
        case EntityKind::EventEntity:
            return "EventEntity";
        case EntityKind::IntervalEntity:
            return "IntervalEntity";
        case EntityKind::MaskEntity:
            return "MaskEntity";
        case EntityKind::TimeEntity:
            return "TimeEntity";
        case EntityKind::ContainerEntity:
            return "ContainerEntity";
        case EntityKind::TimeFrameEntity:
            return "TimeFrameEntity";
    }
    return "UnknownEntityKind";
}

/**
 * @brief Return true if @p kind identifies a discrete element stored inside a DataObject container
 *        (PointEntity, LineEntity, EventEntity, IntervalEntity, or MaskEntity).
 */
[[nodiscard]] constexpr bool isDiscreteElementEntityKind(EntityKind kind) noexcept {
    switch (kind) {
        case EntityKind::PointEntity:
        case EntityKind::LineEntity:
        case EntityKind::EventEntity:
        case EntityKind::IntervalEntity:
        case EntityKind::MaskEntity:
            return true;
        case EntityKind::TimeEntity:
        case EntityKind::ContainerEntity:
        case EntityKind::TimeFrameEntity:
            return false;
    }
    return false;
}

/**
 * @brief Return true if @p kind identifies a container-level or clock-level entity
 *        (ContainerEntity or TimeFrameEntity) rather than an element or frame index.
 */
[[nodiscard]] constexpr bool isContainerLevelEntityKind(EntityKind kind) noexcept {
    switch (kind) {
        case EntityKind::ContainerEntity:
        case EntityKind::TimeFrameEntity:
            return true;
        case EntityKind::PointEntity:
        case EntityKind::LineEntity:
        case EntityKind::EventEntity:
        case EntityKind::IntervalEntity:
        case EntityKind::MaskEntity:
        case EntityKind::TimeEntity:
            return false;
    }
    return false;
}

/**
 * @brief Descriptor for a discrete entity, sufficient to regenerate or reason about its origin.
 */
struct EntityDescriptor {
    std::string data_key;   ///< DataManager key for the data object
    EntityKind kind;        ///< Kind of entity
    std::int64_t time_value;///< Time index value of the entity (session index)
    int local_index;        ///< Stable index within the time (0-based). For IntervalEntity,
                            ///< stores the interval end time instead of a storage index.
};

// Internal key used by EntityRegistry maps
struct EntityTupleKey {
    std::string data_key;
    EntityKind kind;
    std::int64_t time_value;// store as primitive for hashing
    int local_index;

    bool operator==(EntityTupleKey const & other) const {
        return kind == other.kind &&
               local_index == other.local_index &&
               time_value == other.time_value &&
               data_key == other.data_key;
    }
};

struct EntityTupleKeyHash {
    std::size_t operator()(EntityTupleKey const & k) const noexcept {
        std::size_t h1 = std::hash<std::string>{}(k.data_key);
        std::size_t h2 = std::hash<std::uint8_t>{}(static_cast<std::uint8_t>(k.kind));
        std::size_t h3 = std::hash<std::int64_t>{}(k.time_value);
        std::size_t h4 = std::hash<int>{}(k.local_index);
        // Combine hashes
        std::size_t seed = h1;
        seed ^= h2 + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
        seed ^= h3 + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
        seed ^= h4 + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
        return seed;
    }
};

/**
 * @brief DataEntry
 * 
 * DataEntry is a struct that holds a data object and its associated EntityId.
 * It is used to store data objects in a data manager.
 */
template<typename TData>
struct DataEntry {
    TData data;
    EntityId entity_id;

    template<typename... TDataArgs>
    DataEntry(EntityId id, TDataArgs &&... args)
        : data(std::forward<TDataArgs>(args)...),
          entity_id(id) {}
};


#endif// ENTITYTYPES_HPP

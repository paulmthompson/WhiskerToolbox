/**
 * @file EntityTypes.hpp
 * @brief Core type definitions for the Entity identification system
 * @ingroup Entity
 *
 * This header defines the fundamental types used throughout the Entity library:
 * - EntityId: Opaque identifier for discrete elements, frames, containers, and clocks
 * - GroupId: Opaque identifier for user-defined or statistical groups of entities
 * - ConditionFactorId: Opaque identifier for mutually exclusive experimental Condition Factors
 * - VersionedEntityId: Pair of EntityId and 32-bit edit_version for provenance DAG edges
 * - EntityKind: Classification of entity types (elements, TimeEntity, ContainerEntity, TimeFrameEntity)
 */
#ifndef ENTITYTYPES_HPP
#define ENTITYTYPES_HPP

#include "EntityId.hpp"// EntityId definition

#include <array>
#include <compare>
#include <cstdint>
#include <functional>// std::hash
#include <iosfwd>
#include <optional>
#include <string_view>

/**
 * @brief Opaque 64-bit identifier for a user-defined or statistical group of entities
 *        (`0` = null / unassigned sentinel).
 */
struct GroupId {
    constexpr GroupId() noexcept = default;

    explicit constexpr GroupId(std::uint64_t value) noexcept
        : id{value} {}

    std::uint64_t id{0};

    [[nodiscard]] constexpr bool isValid() const noexcept {
        return id != 0;
    }

    [[nodiscard]] constexpr bool operator==(GroupId const & other) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(GroupId const & other) const noexcept = default;
};

/**
 * @brief Opaque 64-bit identifier for an experimental Condition Factor grouping mutually
 *        exclusive level groups (`0` = null / unassigned sentinel).
 */
struct ConditionFactorId {
    constexpr ConditionFactorId() noexcept = default;

    explicit constexpr ConditionFactorId(std::uint64_t value) noexcept
        : id{value} {}

    std::uint64_t id{0};

    [[nodiscard]] constexpr bool isValid() const noexcept {
        return id != 0;
    }

    [[nodiscard]] constexpr bool operator==(ConditionFactorId const & other) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(ConditionFactorId const & other) const noexcept = default;
};

template<typename CharT, typename Traits>
std::basic_ostream<CharT, Traits> & operator<<(
        std::basic_ostream<CharT, Traits> & os,
        GroupId const & g) {
    return os << g.id;
}

template<typename CharT, typename Traits>
std::basic_ostream<CharT, Traits> & operator<<(
        std::basic_ostream<CharT, Traits> & os,
        ConditionFactorId const & f) {
    return os << f.id;
}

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
 * @brief Hash function specializations for EntityId, GroupId, ConditionFactorId, and
 *        VersionedEntityId in unordered containers.
 */
template<>
struct std::hash<EntityId> {
    std::size_t operator()(EntityId const & e) const noexcept {
        return std::hash<std::uint64_t>{}(e.id);
    }
};

template<>
struct std::hash<GroupId> {
    std::size_t operator()(GroupId const & g) const noexcept {
        return std::hash<std::uint64_t>{}(g.id);
    }
};

template<>
struct std::hash<ConditionFactorId> {
    std::size_t operator()(ConditionFactorId const & f) const noexcept {
        return std::hash<std::uint64_t>{}(f.id);
    }
};

template<>
struct std::hash<VersionedEntityId> {
    std::size_t operator()(VersionedEntityId const & v) const noexcept {
        std::size_t const h1 = std::hash<std::uint64_t>{}(v.id.id);
        std::size_t const h2 = std::hash<std::uint32_t>{}(v.version);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6U) + (h1 >> 2U));
    }
};

/**
 * @brief Materialization / lifecycle state of a ContainerEntity or TimeFrameEntity in EntityRegistry.
 */
enum class AnchorState : std::uint8_t {
    LiveInMemory = 0,    ///< Materialized derived container (or live detached DataObject)
    PinnedByConsumer = 1,///< Retained in memory as an active consumer checkpoint
    DiskBackedAnchor = 2,///< Root container backed by a reproducible file on disk
    GeneratorAnchor = 3, ///< Root container synthesized deterministically from parameters
    EvictedEphemeral = 4,///< Unloaded intermediate container whose provenance recipe remains in DAG
    InMemoryRoot = 5     ///< Root container created purely in RAM with no disk/generator recipe
};

/**
 * @brief Convert an AnchorState enumerator to its canonical string name.
 */
[[nodiscard]] constexpr std::string_view anchorStateToString(AnchorState state) noexcept {
    switch (state) {
        case AnchorState::LiveInMemory:
            return "LiveInMemory";
        case AnchorState::PinnedByConsumer:
            return "PinnedByConsumer";
        case AnchorState::DiskBackedAnchor:
            return "DiskBackedAnchor";
        case AnchorState::GeneratorAnchor:
            return "GeneratorAnchor";
        case AnchorState::EvictedEphemeral:
            return "EvictedEphemeral";
        case AnchorState::InMemoryRoot:
            return "InMemoryRoot";
    }
    return "UnknownAnchorState";
}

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
 * @brief Canonical array of all `EntityKind` enumerators.
 */
inline constexpr std::array<EntityKind, 8> kAllEntityKinds{
        EntityKind::PointEntity,
        EntityKind::LineEntity,
        EntityKind::EventEntity,
        EntityKind::IntervalEntity,
        EntityKind::MaskEntity,
        EntityKind::TimeEntity,
        EntityKind::ContainerEntity,
        EntityKind::TimeFrameEntity};

/**
 * @brief Parse a canonical `EntityKind` string name back into an `EntityKind` enumerator.
 *
 * Derived directly from `entityKindToString()` so there is a single authoritative string table.
 */
[[nodiscard]] constexpr std::optional<EntityKind> entityKindFromString(
        std::string_view str) noexcept {
    for (EntityKind const kind: kAllEntityKinds) {
        if (entityKindToString(kind) == str) {
            return kind;
        }
    }
    return std::nullopt;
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
 * @brief Outcome of a single-lock hosted container registration probe in `EntityRegistry`.
 */
enum class HostedRegistrationOutcome : std::uint8_t {
    RegisteredFresh = 0, ///< Registered new (or promoted pre-registered/preview) container in 1 lock
    ClockNotFound = 1,   ///< `time_key` did not resolve to a hosted `TimeFrameEntity`
    ExistingHostedKey = 2///< `data_key` already maps to a live hosted `ContainerEntity` (Mode 2/3 path)
};

/**
 * @brief Result returned by `EntityRegistry::tryRegisterFreshHostedContainer()`.
 */
struct HostedRegistrationResult {
    HostedRegistrationOutcome outcome{HostedRegistrationOutcome::ClockNotFound};
    EntityId clock_id{0};
    EntityId container_id{0};
    std::uint32_t synced_version{0};
};

#endif// ENTITYTYPES_HPP

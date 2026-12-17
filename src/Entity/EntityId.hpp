/**
 * @file EntityId.hpp
 * @brief Session-unique 64-bit opaque identifier for entities, containers, and clocks.
 * @ingroup Entity
 */
#ifndef NEURALYZER_ENTITYID_HPP
#define NEURALYZER_ENTITYID_HPP

#include <compare>
#include <cstdint>

/**
 * @brief Opaque 64-bit identifier for a discrete element, time point, DataObject container,
 *        or TimeFrame clock within the current session (`0` = null / unregistered sentinel).
 */
struct EntityId {
    constexpr EntityId() noexcept = default;

    explicit constexpr EntityId(std::uint64_t value) noexcept
        : id{value} {}

    std::uint64_t id{0};

    [[nodiscard]] constexpr bool isValid() const noexcept {
        return id != 0;
    }

    [[nodiscard]] constexpr bool operator==(EntityId const & other) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(EntityId const & other) const noexcept = default;
};

#endif// NEURALYZER_ENTITYID_HPP

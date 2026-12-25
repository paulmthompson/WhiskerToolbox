/**
 * @file ContainerTypeIndex.hpp
 * @brief Runtime and compile-time `std::type_index` and string mapping for data container types
 *
 * Bridges compile-time `DataTypeTraits` with runtime `std::type_index` and string identifiers so
 * type-erased registries, pipeline resolvers, and table builders can translate between element
 * types, container types, and canonical names without hard-coding per-container branches.
 * Non-throwing `try*` queries return `std::nullopt` for container-only or unrecognized types so
 * callers never rely on exceptions for normal type-probing control flow.
 *
 * @note Owns static container/element type correspondence only; does not inspect live container
 *       instances or `DataManager` state.
 */

#ifndef NEURALYZER_CONTAINER_TYPE_INDEX_HPP
#define NEURALYZER_CONTAINER_TYPE_INDEX_HPP

#include "TypeTraits/DataTypeTraits.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <typeindex>

namespace Neuralyzer::TypeTraits {

/// @brief Runtime and compile-time mapping between element/container types, strings, and raggedness.
class TypeIndexMapper {
public:
    /// @brief Map element type_index to default container type_index, or `std::nullopt` if unmapped.
    /// @note `float` maps to `RaggedAnalogTimeSeries`; contextual ragged vs. dense resolution lives in callers.
    [[nodiscard]] static std::optional<std::type_index> tryElementToContainer(
            std::type_index element_type) noexcept;

    /// @brief Map container type_index to element type_index, or `std::nullopt` for container-only types.
    [[nodiscard]] static std::optional<std::type_index> tryContainerToElement(
            std::type_index container_type) noexcept;

    /// @brief Resolve long or short container name to type_index, or `std::nullopt` if unknown.
    [[nodiscard]] static std::optional<std::type_index> tryStringToContainer(
            std::string_view name) noexcept;

    /// @brief Map element type_index to default container type_index.
    /// @note `float` maps to `RaggedAnalogTimeSeries`; contextual ragged vs. dense resolution lives in callers.
    [[nodiscard]] static std::type_index elementToContainer(std::type_index element_type);

    /// @brief Map container type_index to element type_index.
    [[nodiscard]] static std::type_index containerToElement(std::type_index container_type);

    /// @brief Compile-time canonical container name (e.g. "MaskData").
    template<HasDataTraits Container>
    [[nodiscard]] static consteval std::string_view containerToString() noexcept {
        return Neuralyzer::TypeTraits::containerToString<Container>();
    }

    /// @brief Runtime long container name (e.g. "MaskData") or "Unknown".
    [[nodiscard]] static std::string containerToString(std::type_index container_type);

    /// @brief Resolve long or short container name to type_index.
    /// @throws std::runtime_error if name is unknown.
    [[nodiscard]] static std::type_index stringToContainer(std::string const & name);

    /// @brief Whether the container holds multiple elements per time frame.
    /// @return false for unknown types.
    [[nodiscard]] static bool isContainerRagged(std::type_index container_type);
};

}// namespace Neuralyzer::TypeTraits

#endif// NEURALYZER_CONTAINER_TYPE_INDEX_HPP

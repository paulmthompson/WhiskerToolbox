/**
 * @file DataTypeTraits.hpp
 * @brief Compile-time traits, concepts, and consteval metadata queries for DataObject containers.
 *
 * Defines the intrusive `DataTypeTraitsBase` interface and `HasDataTraits` concept so every
 * concrete container advertises its element type, canonical C++ class name, `DM_DataType`
 * category, and structural properties (`is_ragged`, `is_temporal`, `has_entity_ids`,
 * `is_spatial`) at compile time without requiring a central registry or concrete headers.
 *
 * @note Intentionally limited to zero-dependency compile-time traits over `DataTypeEnum`;
 *       runtime `std::type_index` tables, string formatting/parsing, and container storage
 *       live in upper-tier libraries.
 */
#ifndef NEURALYZER_DATA_TYPE_TRAITS_HPP
#define NEURALYZER_DATA_TYPE_TRAITS_HPP

#include "DataTypeEnum/DM_DataType.hpp"

#include <concepts>
#include <string_view>
#include <type_traits>

namespace Neuralyzer::TypeTraits {

/**
 * @brief Base trait structure for data container types
 * 
 * This provides a standardized interface for describing properties of data containers.
 * Each container type should define a nested `DataTraits` struct that inherits from
 * or conforms to this interface.
 * 
 * @tparam Container The container type (e.g., MaskData, LineData)
 * @tparam Element The element type stored in the container (e.g., Mask2D, Line2D)
 */
template<typename Container, typename Element>
struct DataTypeTraitsBase {
    using container_type = Container;
    using element_type = Element;

    /// Canonical C++ container class name (e.g., "MaskData", "TensorData")
    static constexpr std::string_view type_name{};

    /// Corresponding DM_DataType enumerator
    static constexpr DM_DataType dm_data_type = DM_DataType::Unknown;

    /// True if container can hold multiple elements per time point
    static constexpr bool is_ragged = false;

    /// True if container has a TimeFrame association
    static constexpr bool is_temporal = true;

    /// True if elements in container have EntityId tracking
    static constexpr bool has_entity_ids = false;

    /// True if container represents spatial data (custom property example)
    static constexpr bool is_spatial = false;
};

/**
 * @brief Concept for types that provide DataTraits
 * 
 * A type satisfies this concept if it has a nested DataTraits type with
 * the required properties.
 */
template<typename T>
concept HasDataTraits = requires {
    typename T::DataTraits;
    typename T::DataTraits::container_type;
    typename T::DataTraits::element_type;
    { T::DataTraits::type_name } -> std::convertible_to<std::string_view>;
    { T::DataTraits::dm_data_type } -> std::convertible_to<DM_DataType>;
    { T::DataTraits::is_ragged } -> std::convertible_to<bool>;
    { T::DataTraits::is_temporal } -> std::convertible_to<bool>;
    { T::DataTraits::has_entity_ids } -> std::convertible_to<bool>;
    { T::DataTraits::is_spatial } -> std::convertible_to<bool>;
};

/**
 * @brief Helper to access traits (with SFINAE for types without traits)
 */
template<typename T>
struct TraitsOf {
    static_assert(HasDataTraits<T>, "Type must define DataTraits");
    using type = typename T::DataTraits;
};

template<typename T>
using TraitsOf_t = typename TraitsOf<T>::type;

// Convenience aliases for common trait queries
template<typename T>
using element_type_t = typename TraitsOf_t<T>::element_type;

template<typename T>
inline constexpr std::string_view container_name_v = TraitsOf_t<T>::type_name;

template<typename T>
inline constexpr DM_DataType dm_data_type_v = TraitsOf_t<T>::dm_data_type;

template<typename T>
inline constexpr bool is_ragged_v = TraitsOf_t<T>::is_ragged;

template<typename T>
inline constexpr bool is_temporal_v = TraitsOf_t<T>::is_temporal;

template<typename T>
inline constexpr bool has_entity_ids_v = TraitsOf_t<T>::has_entity_ids;

template<typename T>
inline constexpr bool is_spatial_v = TraitsOf_t<T>::is_spatial;

/**
 * @brief Compile-time canonical C++ class name for @p Container (e.g., "PointData", "TensorData").
 *
 * Evaluated strictly at compile time; fails via static_assert if DataTraits::type_name is empty.
 */
template<HasDataTraits Container>
[[nodiscard]] consteval std::string_view containerToString() noexcept {
    static_assert(!TraitsOf_t<Container>::type_name.empty(),
                  "Container::DataTraits::type_name must be defined and non-empty");
    return TraitsOf_t<Container>::type_name;
}

/**
 * @brief Compile-time DM_DataType mapping for @p Container.
 *
 * Evaluated strictly at compile time; fails via static_assert if DataTraits::dm_data_type is Unknown.
 */
template<HasDataTraits Container>
[[nodiscard]] consteval DM_DataType containerToDmDataType() noexcept {
    static_assert(TraitsOf_t<Container>::dm_data_type != DM_DataType::Unknown,
                  "Container::DataTraits::dm_data_type must be defined and not DM_DataType::Unknown");
    return TraitsOf_t<Container>::dm_data_type;
}

/**
 * @brief Concepts based on trait properties
 */
template<typename T>
concept RaggedContainer = HasDataTraits<T> && is_ragged_v<T>;

template<typename T>
concept TemporalContainer = HasDataTraits<T> && is_temporal_v<T>;

template<typename T>
concept EntityTrackedContainer = HasDataTraits<T> && has_entity_ids_v<T>;

template<typename T>
concept SpatialContainer = HasDataTraits<T> && is_spatial_v<T>;

}// namespace Neuralyzer::TypeTraits

#endif// NEURALYZER_DATA_TYPE_TRAITS_HPP

/**
 * @file DataTypeIndexBridge.hpp
 * @brief Bidirectional runtime bridge between `DM_DataType`, `std::type_index`, and `DataTypeVariant`.
 *
 * Centralizes translation from `DM_DataType` enumerators and runtime `DataTypeVariant` instances
 * to container `std::type_index` identifiers and logical element/row counts so container consumers
 * do not duplicate `std::visit` dispatch tables.
 *
 * @note Inspects only container type tags and element/row cardinalities; does not depend on
 *       `DataManager` key state.
 */

#ifndef NEURALYZER_DATA_TYPE_INDEX_BRIDGE_HPP
#define NEURALYZER_DATA_TYPE_INDEX_BRIDGE_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "DataTypeEnum/DM_DataType.hpp"

#include <cstddef>
#include <optional>
#include <typeindex>

namespace Neuralyzer::TypeTraits {

/// @brief Map DM_DataType to the corresponding container std::type_index.
/// @throws std::runtime_error for types that cannot be used as pipeline sources
///         (Video, Images, Time, Unknown).
[[nodiscard]] std::type_index dmDataTypeToContainerTypeIndex(DM_DataType type);

/// @brief Non-throwing variant of dmDataTypeToContainerTypeIndex().
/// @return Matching container std::type_index, or std::nullopt when @p type has no container mapping.
[[nodiscard]] std::optional<std::type_index> tryDmDataTypeToContainerTypeIndex(DM_DataType type);

/// @brief Reverse map container type_index to DM_DataType when unambiguous.
[[nodiscard]] std::optional<DM_DataType> containerTypeIndexToDmDataType(std::type_index container_type);

/// @brief Return the pointee container `std::type_index` for the active alternative of @p var
///        (even if the `std::shared_ptr` is null).
[[nodiscard]] std::type_index variantContainerTypeIndex(DataTypeVariant const & var) noexcept;

/// @brief Return the `DM_DataType` for a non-null container inside @p var, or `DM_DataType::Unknown`
///        when the held `std::shared_ptr` is null.
[[nodiscard]] DM_DataType variantToDmDataType(DataTypeVariant const & var) noexcept;

/// @brief Return the logical flat element/sample/row count of a non-null data container in @p var,
///        or `std::nullopt` when @p var holds a null pointer or non-tabular media (`MediaData`).
[[nodiscard]] std::optional<std::size_t> variantElementCount(DataTypeVariant const & var) noexcept;

}// namespace Neuralyzer::TypeTraits

#endif// NEURALYZER_DATA_TYPE_INDEX_BRIDGE_HPP

/**
 * @file RaggedElementTraits.hpp
 * @brief Compile-time traits mapping ragged element payload types to `DM_DataType` and `EntityKind` metadata.
 *
 * `RaggedTimeSeries<TData>` uses `RaggedElementTraits<TData>` to query `DM_DataType` and
 * `EntityKind` without hardcoding concrete element types inside the generic ragged container
 * template. Concrete payload headers specialize this trait alongside their container definition.
 *
 * @note Owns only the open primary trait template; domain-specific specializations live in
 *       consuming headers.
 */

#ifndef RAGGED_ELEMENT_TRAITS_HPP
#define RAGGED_ELEMENT_TRAITS_HPP

#include "DataTypeEnum/DM_DataType.hpp"
#include "Entity/EntityTypes.hpp"

/**
 * @brief Primary traits template for element types stored in `RaggedTimeSeries<TData>`.
 *
 * Specialize for each payload type registered with `EntityRegistry` or classified by `DM_DataType`.
 *
 * @tparam TData Element payload type stored in each ragged entry.
 */
template<typename TData>
struct RaggedElementTraits {
    static constexpr DM_DataType dm_data_type = DM_DataType::Unknown;
    static constexpr bool has_entity_kind = false;
    static constexpr EntityKind entity_kind = EntityKind::ContainerEntity;
};

#endif// RAGGED_ELEMENT_TRAITS_HPP

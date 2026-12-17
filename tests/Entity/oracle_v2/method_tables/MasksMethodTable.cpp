/**
 * @file MasksMethodTable.cpp
 * @brief Declarative DataObjectMethodTable<MaskData> bindings
 */
#include "oracle_v2/DataObjectMethodTable.hpp"

#include "Masks/Mask_Data.hpp"
#include "oracle_v2/method_tables/RaggedMethodTable.hpp"

namespace Neuralyzer::Entity::OracleV2 {

std::span<DataObjectMethodEntry<MaskData> const>
DataObjectMethodTable<MaskData>::entries() noexcept {
    return MethodTables::RaggedMethodCatalog<MaskData>::kEntries;
}

}// namespace Neuralyzer::Entity::OracleV2

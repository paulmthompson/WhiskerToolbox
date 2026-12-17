/**
 * @file LinesMethodTable.cpp
 * @brief Declarative DataObjectMethodTable<LineData> bindings
 */
#include "oracle_v2/DataObjectMethodTable.hpp"

#include "Lines/Line_Data.hpp"
#include "oracle_v2/method_tables/RaggedMethodTable.hpp"

namespace Neuralyzer::Entity::OracleV2 {

std::span<DataObjectMethodEntry<LineData> const>
DataObjectMethodTable<LineData>::entries() noexcept {
    return MethodTables::RaggedMethodCatalog<LineData>::kEntries;
}

}// namespace Neuralyzer::Entity::OracleV2

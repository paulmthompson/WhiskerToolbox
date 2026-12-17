/**
 * @file PointsMethodTable.cpp
 * @brief Declarative DataObjectMethodTable<PointData> bindings
 */
#include "oracle_v2/DataObjectMethodTable.hpp"

#include "Points/Point_Data.hpp"
#include "oracle_v2/method_tables/RaggedMethodTable.hpp"

namespace Neuralyzer::Entity::OracleV2 {

std::span<DataObjectMethodEntry<PointData> const>
DataObjectMethodTable<PointData>::entries() noexcept {
    return MethodTables::RaggedMethodCatalog<PointData>::kEntries;
}

}// namespace Neuralyzer::Entity::OracleV2

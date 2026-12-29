/**
 * @file DataManagerTypes.cpp
 * @brief Implementation of `DM_DataType` string conversion and parsing wrappers.
 */
#include "DataManagerTypes.hpp"

std::string convert_data_type_to_string(DM_DataType const type) {
    return std::string{dataTypeKey(type)};
}

DM_DataType stringToDataType(std::string_view const data_type_str) {
    for (auto const & desc: kDataTypeDescriptors) {
        if (desc.type != DM_DataType::Unknown && data_type_str == desc.canonical_key) {
            return desc.type;
        }
    }
    for (auto const & entry: kLegacyDataTypeAliases) {
        if (data_type_str == entry.alias) {
            return entry.type;
        }
    }
    return DM_DataType::Unknown;
}

std::optional<DM_DataType> parseDataTypeName(std::string_view const name) {
    return parseDataType(name);
}

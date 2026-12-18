/**
 * @file DataManagerTypes.hpp
 * @brief Core `DataTypeVariant`, `DataInfo`, `DataGroup`, and `DM_DataType` string conversion utilities.
 */
#ifndef DATAMANAGERTYPES_HPP
#define DATAMANAGERTYPES_HPP

#include "DataTypeEnum/DM_DataType.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

using DataTypeVariant = std::variant<
        std::shared_ptr<MediaData>,
        std::shared_ptr<PointData>,
        std::shared_ptr<LineData>,
        std::shared_ptr<MaskData>,
        std::shared_ptr<AnalogTimeSeries>,
        std::shared_ptr<RaggedAnalogTimeSeries>,
        std::shared_ptr<DigitalEventSeries>,
        std::shared_ptr<DigitalIntervalSeries>,
        std::shared_ptr<TensorData>>;

struct DataInfo {
    std::string key;
    std::string data_class;
    std::string color;
};

struct DataGroup {
    std::string groupName;
    std::vector<std::string> dataKeys;
};

/**
 * @brief Convert a `DM_DataType` enumerator to its canonical snake_case JSON/display string.
 */
[[nodiscard]] std::string convert_data_type_to_string(DM_DataType type);

/**
 * @brief Parse a snake_case JSON config `data_type` string (e.g. `"points"`, `"analog"`, `"time"`) into `DM_DataType`.
 * @return Matching `DM_DataType`, or `DM_DataType::Unknown` if unrecognized.
 */
[[nodiscard]] DM_DataType stringToDataType(std::string_view data_type_str);

/**
 * @brief Parse either a snake_case JSON config name (e.g. `"points"`) or C++ container name (e.g. `"PointData"`).
 * @return Matching `DM_DataType`, or `std::nullopt` if unrecognized.
 */
[[nodiscard]] std::optional<DM_DataType> parseDataTypeName(std::string_view name);

#endif// DATAMANAGERTYPES_HPP

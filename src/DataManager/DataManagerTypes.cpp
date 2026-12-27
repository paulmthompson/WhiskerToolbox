/**
 * @file DataManagerTypes.cpp
 * @brief Implementation of `DM_DataType` string conversion and parsing utilities.
 */
#include "DataManagerTypes.hpp"

std::string convert_data_type_to_string(DM_DataType const type) {
    switch (type) {
        case DM_DataType::Video:
            return "video";
        case DM_DataType::Images:
            return "images";
        case DM_DataType::Media:
            return "media";
        case DM_DataType::Points:
            return "points";
        case DM_DataType::Mask:
            return "mask";
        case DM_DataType::Line:
            return "line";
        case DM_DataType::Analog:
            return "analog";
        case DM_DataType::RaggedAnalog:
            return "ragged_analog";
        case DM_DataType::DigitalEvent:
            return "digital_event";
        case DM_DataType::DigitalInterval:
            return "digital_interval";
        case DM_DataType::Tensor:
            return "tensor";
        case DM_DataType::Time:
            return "time";
        case DM_DataType::Unknown:
            return "unknown";
    }
    return "unknown";
}

DM_DataType stringToDataType(std::string_view const data_type_str) {
    if (data_type_str == "video") return DM_DataType::Video;
    if (data_type_str == "images") return DM_DataType::Images;
    if (data_type_str == "media") return DM_DataType::Media;
    if (data_type_str == "points") return DM_DataType::Points;
    if (data_type_str == "mask") return DM_DataType::Mask;
    if (data_type_str == "line") return DM_DataType::Line;
    if (data_type_str == "analog") return DM_DataType::Analog;
    if (data_type_str == "ragged_analog") return DM_DataType::RaggedAnalog;
    if (data_type_str == "digital_event") return DM_DataType::DigitalEvent;
    if (data_type_str == "digital_interval") return DM_DataType::DigitalInterval;
    if (data_type_str == "tensor") return DM_DataType::Tensor;
    if (data_type_str == "time") return DM_DataType::Time;
    return DM_DataType::Unknown;
}

std::optional<DM_DataType> parseDataTypeName(std::string_view const name) {
    if (auto const dt = stringToDataType(name); dt != DM_DataType::Unknown) {
        return dt;
    }
    if (name == "MediaData") return DM_DataType::Media;
    if (name == "PointData") return DM_DataType::Points;
    if (name == "LineData") return DM_DataType::Line;
    if (name == "MaskData") return DM_DataType::Mask;
    if (name == "AnalogTimeSeries") return DM_DataType::Analog;
    if (name == "RaggedAnalogTimeSeries") return DM_DataType::RaggedAnalog;
    if (name == "DigitalEventSeries") return DM_DataType::DigitalEvent;
    if (name == "DigitalIntervalSeries") return DM_DataType::DigitalInterval;
    if (name == "TensorData") return DM_DataType::Tensor;
    if (name == "TimeFrame") return DM_DataType::Time;
    return std::nullopt;
}

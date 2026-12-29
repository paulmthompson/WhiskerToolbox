/**
 * @file DataManagerTypes.hpp
 * @brief Core `DataTypeVariant`, `DataInfo`, `DataGroup`, and canonical `DM_DataType` string descriptors.
 *
 * Centralizes all string representations for `DM_DataType` (`snake_case` canonical keys,
 * `PascalCase` C++ class names, and human-readable display labels) in a single `constexpr`
 * descriptor table so config loaders, commands, type-index bridges, and display formatters
 * never maintain divergent string switches. Parsing is permissive across canonical keys,
 * class names, and isolated legacy aliases (`"video"`, `"images"`), while formatting requires
 * callers to choose an explicit representation.
 *
 * @note Owns type-tag metadata and variant aliases only; runtime `std::type_index` mapping
 *       lives in `DataTypeIndexBridge.hpp` / `ContainerTypeIndex.hpp`, and container storage
 *       lives in `DataManager`.
 */
#ifndef DATAMANAGERTYPES_HPP
#define DATAMANAGERTYPES_HPP

#include "DataTypeEnum/DM_DataType.hpp"

#include <array>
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
 * @brief Canonical string representations for a single `DM_DataType` enumerator.
 */
struct DataTypeDescriptor {
    DM_DataType type;
    std::string_view canonical_key;///< snake_case canonical config / snapshot key (e.g. `"digital_event"`)
    std::string_view class_name;   ///< PascalCase C++ class name (e.g. `"DigitalEventSeries"`)
    std::string_view display_name; ///< Human-readable display label (e.g. `"Digital Event Series"`)
};

/**
 * @brief Legacy input string alias mapped to a canonical `DM_DataType`.
 */
struct DataTypeAlias {
    std::string_view alias;
    DM_DataType type;
};

/**
 * @brief Single source of truth for all `DM_DataType` string representations.
 */
inline constexpr std::array<DataTypeDescriptor, 11> kDataTypeDescriptors{{
        {.type = DM_DataType::Media, .canonical_key = "media", .class_name = "MediaData", .display_name = "Media Data"},
        {.type = DM_DataType::Points, .canonical_key = "points", .class_name = "PointData", .display_name = "Point Data"},
        {.type = DM_DataType::Mask, .canonical_key = "mask", .class_name = "MaskData", .display_name = "Mask Data"},
        {.type = DM_DataType::Line, .canonical_key = "line", .class_name = "LineData", .display_name = "Line Data"},
        {.type = DM_DataType::Analog, .canonical_key = "analog", .class_name = "AnalogTimeSeries", .display_name = "Analog Time Series"},
        {.type = DM_DataType::RaggedAnalog, .canonical_key = "ragged_analog", .class_name = "RaggedAnalogTimeSeries", .display_name = "Ragged Analog Time Series"},
        {.type = DM_DataType::DigitalEvent, .canonical_key = "digital_event", .class_name = "DigitalEventSeries", .display_name = "Digital Event Series"},
        {.type = DM_DataType::DigitalInterval, .canonical_key = "digital_interval", .class_name = "DigitalIntervalSeries", .display_name = "Digital Interval Series"},
        {.type = DM_DataType::Tensor, .canonical_key = "tensor", .class_name = "TensorData", .display_name = "Tensor Data"},
        {.type = DM_DataType::Time, .canonical_key = "time", .class_name = "TimeFrame", .display_name = "Time Frame"},
        {.type = DM_DataType::Unknown, .canonical_key = "unknown", .class_name = "Unknown", .display_name = "Unknown"},
}};

/**
 * @brief Legacy JSON `data_type` aliases accepted on input for backward compatibility.
 */
inline constexpr std::array<DataTypeAlias, 2> kLegacyDataTypeAliases{{
        {.alias = "video", .type = DM_DataType::Media},
        {.alias = "images", .type = DM_DataType::Media},
}};

/**
 * @brief Return the canonical snake_case key for @p type (e.g. `"media"`, `"digital_event"`, `"unknown"`).
 */
[[nodiscard]] constexpr std::string_view dataTypeKey(DM_DataType type) noexcept {
    for (auto const & desc: kDataTypeDescriptors) {
        if (desc.type == type) {
            return desc.canonical_key;
        }
    }
    return "unknown";
}

/**
 * @brief Return the canonical PascalCase C++ class name for @p type (e.g. `"MediaData"`, `"TimeFrame"`, `"Unknown"`).
 */
[[nodiscard]] constexpr std::string_view dataTypeClassName(DM_DataType type) noexcept {
    for (auto const & desc: kDataTypeDescriptors) {
        if (desc.type == type) {
            return desc.class_name;
        }
    }
    return "Unknown";
}

/**
 * @brief Return the human-readable display name for @p type (e.g. `"Media Data"`, `"Digital Event Series"`).
 */
[[nodiscard]] constexpr std::string_view dataTypeDisplayName(DM_DataType type) noexcept {
    for (auto const & desc: kDataTypeDescriptors) {
        if (desc.type == type) {
            return desc.display_name;
        }
    }
    return "Unknown";
}

/**
 * @brief Parse any canonical snake_case key, PascalCase C++ class name, or legacy alias into `DM_DataType`.
 * @return Matching concrete `DM_DataType` (never `DM_DataType::Unknown`), or `std::nullopt` if unrecognized.
 */
[[nodiscard]] constexpr std::optional<DM_DataType> parseDataType(std::string_view name) noexcept {
    for (auto const & desc: kDataTypeDescriptors) {
        if (desc.type == DM_DataType::Unknown) {
            continue;
        }
        if (name == desc.canonical_key || name == desc.class_name) {
            return desc.type;
        }
    }
    for (auto const & entry: kLegacyDataTypeAliases) {
        if (name == entry.alias) {
            return entry.type;
        }
    }
    return std::nullopt;
}

/**
 * @brief Convert a `DM_DataType` enumerator to its canonical snake_case JSON/display string.
 */
[[nodiscard]] std::string convert_data_type_to_string(DM_DataType type);

/**
 * @brief Parse a snake_case JSON config `data_type` string (e.g. `"points"`, `"analog"`, `"time"`,
 *        or legacy `"video"` / `"images"`) into `DM_DataType`.
 * @return Matching `DM_DataType`, or `DM_DataType::Unknown` if unrecognized.
 */
[[nodiscard]] DM_DataType stringToDataType(std::string_view data_type_str);

/**
 * @brief Parse either a snake_case JSON config name (e.g. `"points"`), legacy alias, or C++ container name (e.g. `"PointData"`).
 * @return Matching `DM_DataType`, or `std::nullopt` if unrecognized.
 */
[[nodiscard]] std::optional<DM_DataType> parseDataTypeName(std::string_view name);

#endif// DATAMANAGERTYPES_HPP

/// @file DataTypeIndexBridge.cpp
/// @brief Bridge DM_DataType enum values to container std::type_index.

#include "DataTypeIndexBridge.hpp"

#include "ContainerTypeIndex.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"

#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <variant>

namespace Neuralyzer::TypeTraits {

std::optional<std::type_index> tryDmDataTypeToContainerTypeIndex(DM_DataType type) {
    switch (type) {
        case DM_DataType::Analog:
            return TypeIndexMapper::stringToContainer("AnalogTimeSeries");
        case DM_DataType::RaggedAnalog:
            return TypeIndexMapper::stringToContainer("RaggedAnalogTimeSeries");
        case DM_DataType::Mask:
            return TypeIndexMapper::stringToContainer("MaskData");
        case DM_DataType::Line:
            return TypeIndexMapper::stringToContainer("LineData");
        case DM_DataType::Points:
            return TypeIndexMapper::stringToContainer("PointData");
        case DM_DataType::DigitalEvent:
            return TypeIndexMapper::stringToContainer("DigitalEventSeries");
        case DM_DataType::DigitalInterval:
            return TypeIndexMapper::stringToContainer("DigitalIntervalSeries");
        case DM_DataType::Tensor:
            return TypeIndexMapper::stringToContainer("TensorData");
        default:
            return std::nullopt;
    }
}

std::type_index dmDataTypeToContainerTypeIndex(DM_DataType type) {
    if (auto const mapped = tryDmDataTypeToContainerTypeIndex(type)) {
        return *mapped;
    }
    throw std::runtime_error(
            "dmDataTypeToContainerTypeIndex: unsupported DM_DataType for pipeline source");
}

std::optional<DM_DataType> containerTypeIndexToDmDataType(std::type_index container_type) {
    static std::unordered_map<std::type_index, DM_DataType> const map = {
            {typeid(MaskData), containerToDmDataType<MaskData>()},
            {typeid(LineData), containerToDmDataType<LineData>()},
            {typeid(PointData), containerToDmDataType<PointData>()},
            {typeid(AnalogTimeSeries), containerToDmDataType<AnalogTimeSeries>()},
            {typeid(RaggedAnalogTimeSeries), containerToDmDataType<RaggedAnalogTimeSeries>()},
            {typeid(DigitalEventSeries), containerToDmDataType<DigitalEventSeries>()},
            {typeid(DigitalIntervalSeries), containerToDmDataType<DigitalIntervalSeries>()},
            {typeid(TensorData), containerToDmDataType<TensorData>()},
    };

    auto const it = map.find(container_type);
    if (it != map.end()) {
        return it->second;
    }
    return std::nullopt;
}

// NOLINTNEXTLINE(bugprone-exception-escape) -- DataTypeVariant holds only noexcept-movable shared_ptr alternatives
std::type_index variantContainerTypeIndex(DataTypeVariant const & var) noexcept {
    return std::visit(
            [](auto const & ptr) noexcept -> std::type_index {
                using T = std::decay_t<decltype(*ptr)>;
                return std::type_index(typeid(T));
            },
            var);
}

// NOLINTNEXTLINE(bugprone-exception-escape) -- DataTypeVariant holds only noexcept-movable shared_ptr alternatives
DM_DataType variantToDmDataType(DataTypeVariant const & var) noexcept {
    return std::visit(
            [](auto const & ptr) noexcept -> DM_DataType {
                if (!ptr) {
                    return DM_DataType::Unknown;
                }
                using T = std::decay_t<decltype(*ptr)>;
                if constexpr (HasDataTraits<T>) {
                    return dm_data_type_v<T>;
                } else {
                    return ptr->getMediaType() == MediaData::MediaType::Images
                                   ? DM_DataType::Images
                                   : DM_DataType::Video;
                }
            },
            var);
}

// NOLINTNEXTLINE(bugprone-exception-escape) -- DataTypeVariant holds only noexcept-movable shared_ptr alternatives
std::optional<std::size_t> variantElementCount(DataTypeVariant const & var) noexcept {
    return std::visit(
            [](auto const & ptr) noexcept -> std::optional<std::size_t> {
                if (!ptr) {
                    return std::nullopt;
                }
                using T = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    return ptr->getNumSamples();
                } else if constexpr (std::is_same_v<T, PointData> ||
                                     std::is_same_v<T, LineData> ||
                                     std::is_same_v<T, MaskData> ||
                                     std::is_same_v<T, RaggedAnalogTimeSeries>) {
                    return ptr->getTotalEntryCount();
                } else if constexpr (std::is_same_v<T, DigitalEventSeries> ||
                                     std::is_same_v<T, DigitalIntervalSeries>) {
                    return ptr->size();
                } else if constexpr (std::is_same_v<T, TensorData>) {
                    return ptr->isEmpty() ? std::size_t{0U} : ptr->numRows();
                } else {
                    return std::nullopt;
                }
            },
            var);
}

}// namespace Neuralyzer::TypeTraits

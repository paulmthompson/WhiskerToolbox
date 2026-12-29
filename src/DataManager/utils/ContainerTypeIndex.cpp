/// @file ContainerTypeIndex.cpp
/// @brief Runtime type_index mapping for DataManager container types.

#include "ContainerTypeIndex.hpp"

#include "DataManager/DataManagerTypes.hpp"
#include "DataTypeIndexBridge.hpp"
#include "TypeTraits/DataTypeTraits.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"

#include <stdexcept>

namespace Neuralyzer::TypeTraits {

namespace {

template<typename... Ts>
struct ContainerTypeList {};

using ManagedContainers = ContainerTypeList<
        MediaData,
        PointData,
        LineData,
        MaskData,
        AnalogTimeSeries,
        RaggedAnalogTimeSeries,
        DigitalEventSeries,
        DigitalIntervalSeries,
        TensorData>;

template<typename... Ts>
[[nodiscard]] bool isRaggedInList(
        ContainerTypeList<Ts...>,
        std::type_index const container_type) noexcept {
    static_assert(sizeof...(Ts) == std::variant_size_v<DataTypeVariant>,
                  "ManagedContainers must cover every DataTypeVariant alternative");
    return ((container_type == typeid(Ts) && is_ragged_v<Ts>) || ...);
}

}// namespace

std::optional<std::type_index> TypeIndexMapper::tryElementToContainer(
        std::type_index element_type) noexcept {
    if (element_type == typeid(Mask2D)) {
        return std::type_index(typeid(MaskData));
    }
    if (element_type == typeid(Line2D)) {
        return std::type_index(typeid(LineData));
    }
    if (element_type == typeid(Point2D<float>)) {
        return std::type_index(typeid(PointData));
    }
    if (element_type == typeid(float)) {
        return std::type_index(typeid(RaggedAnalogTimeSeries));
    }
    if (element_type == typeid(ClockTicks)) {
        return std::type_index(typeid(DigitalEventSeries));
    }
    return std::nullopt;
}

std::optional<std::type_index> TypeIndexMapper::tryContainerToElement(
        std::type_index container_type) noexcept {
    if (container_type == typeid(MaskData)) {
        return std::type_index(typeid(Mask2D));
    }
    if (container_type == typeid(LineData)) {
        return std::type_index(typeid(Line2D));
    }
    if (container_type == typeid(PointData)) {
        return std::type_index(typeid(Point2D<float>));
    }
    if (container_type == typeid(AnalogTimeSeries) ||
        container_type == typeid(RaggedAnalogTimeSeries)) {
        return std::type_index(typeid(float));
    }
    if (container_type == typeid(DigitalEventSeries)) {
        return std::type_index(typeid(ClockTicks));
    }
    return std::nullopt;
}

std::optional<std::type_index> TypeIndexMapper::tryStringToContainer(
        std::string_view name) noexcept {
    if (auto const dm_type = parseDataType(name)) {
        return tryDmDataTypeToContainerTypeIndex(*dm_type);
    }
    return std::nullopt;
}

std::type_index TypeIndexMapper::elementToContainer(std::type_index element_type) {
    if (auto const mapped = tryElementToContainer(element_type)) {
        return *mapped;
    }
    throw std::runtime_error("Unknown element type in mapping");
}

std::type_index TypeIndexMapper::containerToElement(std::type_index container_type) {
    if (auto const mapped = tryContainerToElement(container_type)) {
        return *mapped;
    }
    throw std::runtime_error("Unknown container type in mapping");
}

std::string TypeIndexMapper::containerToString(std::type_index container_type) {
    if (auto const dm_type = containerTypeIndexToDmDataType(container_type)) {
        return std::string{dataTypeClassName(*dm_type)};
    }
    return "Unknown";
}

std::type_index TypeIndexMapper::stringToContainer(std::string const & name) {
    if (auto const mapped = tryStringToContainer(name)) {
        return *mapped;
    }
    throw std::runtime_error("Unknown container name: " + name);
}

bool TypeIndexMapper::isContainerRagged(std::type_index container_type) {
    return isRaggedInList(ManagedContainers{}, container_type);
}

}// namespace Neuralyzer::TypeTraits

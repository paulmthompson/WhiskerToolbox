/// @file ContainerTypeIndex.cpp
/// @brief Runtime type_index mapping for DataManager container types.

#include "ContainerTypeIndex.hpp"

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
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"

#include <array>
#include <stdexcept>
#include <utility>

namespace Neuralyzer::TypeTraits {

namespace {

template<typename Container>
[[nodiscard]] bool isRaggedContainerType(std::type_index container_type) noexcept {
    return container_type == typeid(Container) && is_ragged_v<Container>;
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
    if (name == "MaskData" || name == "mask") {
        return std::type_index(typeid(MaskData));
    }
    if (name == "LineData" || name == "line") {
        return std::type_index(typeid(LineData));
    }
    if (name == "PointData" || name == "points") {
        return std::type_index(typeid(PointData));
    }
    if (name == "AnalogTimeSeries" || name == "analog") {
        return std::type_index(typeid(AnalogTimeSeries));
    }
    if (name == "RaggedAnalogTimeSeries") {
        return std::type_index(typeid(RaggedAnalogTimeSeries));
    }
    if (name == "DigitalEventSeries" || name == "digital_event") {
        return std::type_index(typeid(DigitalEventSeries));
    }
    if (name == "DigitalIntervalSeries" || name == "digital_interval") {
        return std::type_index(typeid(DigitalIntervalSeries));
    }
    if (name == "TensorData" || name == "tensor") {
        return std::type_index(typeid(TensorData));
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
    if (container_type == typeid(MaskData)) {
        return std::string{containerToString<MaskData>()};
    }
    if (container_type == typeid(LineData)) {
        return std::string{containerToString<LineData>()};
    }
    if (container_type == typeid(PointData)) {
        return std::string{containerToString<PointData>()};
    }
    if (container_type == typeid(AnalogTimeSeries)) {
        return std::string{containerToString<AnalogTimeSeries>()};
    }
    if (container_type == typeid(RaggedAnalogTimeSeries)) {
        return std::string{containerToString<RaggedAnalogTimeSeries>()};
    }
    if (container_type == typeid(DigitalEventSeries)) {
        return std::string{containerToString<DigitalEventSeries>()};
    }
    if (container_type == typeid(DigitalIntervalSeries)) {
        return std::string{containerToString<DigitalIntervalSeries>()};
    }
    if (container_type == typeid(TensorData)) {
        return std::string{containerToString<TensorData>()};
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
    return isRaggedContainerType<MaskData>(container_type) ||
           isRaggedContainerType<LineData>(container_type) ||
           isRaggedContainerType<PointData>(container_type) ||
           isRaggedContainerType<RaggedAnalogTimeSeries>(container_type) ||
           isRaggedContainerType<AnalogTimeSeries>(container_type) ||
           isRaggedContainerType<DigitalEventSeries>(container_type) ||
           isRaggedContainerType<DigitalIntervalSeries>(container_type) ||
           isRaggedContainerType<TensorData>(container_type);
}

}// namespace Neuralyzer::TypeTraits

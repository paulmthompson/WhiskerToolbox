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

#include <stdexcept>
#include <unordered_map>

namespace Neuralyzer::TypeTraits {

namespace {

template<typename Container>
[[nodiscard]] bool isRaggedContainerType(std::type_index container_type) {
    return container_type == typeid(Container) && is_ragged_v<Container>;
}

}// namespace

std::type_index TypeIndexMapper::elementToContainer(std::type_index element_type) {
    static std::unordered_map<std::type_index, std::type_index> const map = {
            {typeid(Mask2D), typeid(MaskData)},
            {typeid(Line2D), typeid(LineData)},
            {typeid(Point2D<float>), typeid(PointData)},
            {typeid(float), typeid(RaggedAnalogTimeSeries)},
            {typeid(ClockTicks), typeid(DigitalEventSeries)}};

    auto const it = map.find(element_type);
    if (it != map.end()) {
        return it->second;
    }

    throw std::runtime_error("Unknown element type in mapping");
}

std::type_index TypeIndexMapper::containerToElement(std::type_index container_type) {
    static std::unordered_map<std::type_index, std::type_index> const map = {
            {typeid(MaskData), typeid(Mask2D)},
            {typeid(LineData), typeid(Line2D)},
            {typeid(PointData), typeid(Point2D<float>)},
            {typeid(AnalogTimeSeries), typeid(float)},
            {typeid(RaggedAnalogTimeSeries), typeid(float)},
            {typeid(DigitalEventSeries), typeid(ClockTicks)}};

    auto const it = map.find(container_type);
    if (it != map.end()) {
        return it->second;
    }

    throw std::runtime_error("Unknown container type in mapping");
}

std::string TypeIndexMapper::containerToString(std::type_index container_type) {
    static std::unordered_map<std::type_index, std::string> const map = {
            {typeid(MaskData), std::string{containerToString<MaskData>()}},
            {typeid(LineData), std::string{containerToString<LineData>()}},
            {typeid(PointData), std::string{containerToString<PointData>()}},
            {typeid(AnalogTimeSeries), std::string{containerToString<AnalogTimeSeries>()}},
            {typeid(RaggedAnalogTimeSeries), std::string{containerToString<RaggedAnalogTimeSeries>()}},
            {typeid(DigitalEventSeries), std::string{containerToString<DigitalEventSeries>()}},
            {typeid(DigitalIntervalSeries), std::string{containerToString<DigitalIntervalSeries>()}},
            {typeid(TensorData), std::string{containerToString<TensorData>()}}};

    auto const it = map.find(container_type);
    if (it != map.end()) {
        return it->second;
    }

    return "Unknown";
}

std::type_index TypeIndexMapper::stringToContainer(std::string const & name) {
    static std::unordered_map<std::string, std::type_index> const map = {
            {"MaskData", typeid(MaskData)},
            {"LineData", typeid(LineData)},
            {"PointData", typeid(PointData)},
            {"AnalogTimeSeries", typeid(AnalogTimeSeries)},
            {"RaggedAnalogTimeSeries", typeid(RaggedAnalogTimeSeries)},
            {"DigitalEventSeries", typeid(DigitalEventSeries)},
            {"DigitalIntervalSeries", typeid(DigitalIntervalSeries)},
            {"TensorData", typeid(TensorData)},
            {"mask", typeid(MaskData)},
            {"line", typeid(LineData)},
            {"points", typeid(PointData)},
            {"analog", typeid(AnalogTimeSeries)},
            {"digital_event", typeid(DigitalEventSeries)},
            {"digital_interval", typeid(DigitalIntervalSeries)},
            {"tensor", typeid(TensorData)}};

    auto const it = map.find(name);
    if (it != map.end()) {
        return it->second;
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

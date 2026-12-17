/**
 * @file ContainerTypeIndex.test.cpp
 * @brief Unit tests for container/element type mapping utilities.
 */

#include "DataManager/utils/ContainerTypeIndex.hpp"
#include "DataManager/utils/ContainerElementMapping.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"

#include <catch2/catch_test_macros.hpp>

#include <type_traits>

using namespace Neuralyzer::TypeTraits;

static_assert(std::is_same_v<ElementFor_t<MaskData>, Mask2D>);
static_assert(std::is_same_v<ContainerFor_t<Mask2D>, MaskData>);
static_assert(std::is_same_v<ContainerFor_t<float>, RaggedAnalogTimeSeries>);
static_assert(std::is_same_v<ElementFor_t<DigitalEventSeries>, ClockTicks>);
static_assert(std::is_same_v<ContainerFor_t<ClockTicks>, DigitalEventSeries>);
static_assert(DigitalEventSeries::DataTraits::has_entity_ids);
static_assert(TypeIndexMapper::containerToString<PointData>() == "PointData");
static_assert(TypeIndexMapper::containerToString<LineData>() == "LineData");
static_assert(TypeIndexMapper::containerToString<MaskData>() == "MaskData");
static_assert(TypeIndexMapper::containerToString<DigitalEventSeries>() == "DigitalEventSeries");
static_assert(TypeIndexMapper::containerToString<DigitalIntervalSeries>() == "DigitalIntervalSeries");
static_assert(TypeIndexMapper::containerToString<AnalogTimeSeries>() == "AnalogTimeSeries");
static_assert(TypeIndexMapper::containerToString<RaggedAnalogTimeSeries>() == "RaggedAnalogTimeSeries");
static_assert(TypeIndexMapper::containerToString<TensorData>() == "TensorData");
static_assert(containerToDmDataType<PointData>() == DM_DataType::Points);
static_assert(containerToDmDataType<LineData>() == DM_DataType::Line);
static_assert(containerToDmDataType<MaskData>() == DM_DataType::Mask);
static_assert(containerToDmDataType<DigitalEventSeries>() == DM_DataType::DigitalEvent);
static_assert(containerToDmDataType<DigitalIntervalSeries>() == DM_DataType::DigitalInterval);
static_assert(containerToDmDataType<AnalogTimeSeries>() == DM_DataType::Analog);
static_assert(containerToDmDataType<RaggedAnalogTimeSeries>() == DM_DataType::RaggedAnalog);
static_assert(containerToDmDataType<TensorData>() == DM_DataType::Tensor);

TEST_CASE("TypeIndexMapper resolves container types", "[datamanager][container_type_index]") {
    CHECK_NOTHROW(TypeIndexMapper::stringToContainer("MaskData"));
    CHECK_NOTHROW(TypeIndexMapper::stringToContainer("mask"));
    CHECK_NOTHROW(TypeIndexMapper::stringToContainer("RaggedAnalogTimeSeries"));
}

TEST_CASE("TypeIndexMapper round-trips container and element", "[datamanager][container_type_index]") {
    auto const container = TypeIndexMapper::stringToContainer("MaskData");
    auto const element = TypeIndexMapper::containerToElement(container);
    auto const back = TypeIndexMapper::elementToContainer(element);
    CHECK(back == container);
}

TEST_CASE("TypeIndexMapper reports ragged containers", "[datamanager][container_type_index]") {
    CHECK(TypeIndexMapper::isContainerRagged(typeid(MaskData)));
    CHECK(TypeIndexMapper::isContainerRagged(typeid(RaggedAnalogTimeSeries)));
    CHECK_FALSE(TypeIndexMapper::isContainerRagged(typeid(AnalogTimeSeries)));
}

TEST_CASE("dmDataTypeToContainerTypeIndex bridges DM_DataType", "[datamanager][container_type_index]") {
    auto const mask_index = dmDataTypeToContainerTypeIndex(DM_DataType::Mask);
    CHECK(mask_index == typeid(MaskData));

    auto const dm_type = containerTypeIndexToDmDataType(mask_index);
    REQUIRE(dm_type.has_value());
    CHECK(dm_type == DM_DataType::Mask);
}

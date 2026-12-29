/**
 * @file ContainerTypeIndex.test.cpp
 * @brief Unit tests for container/element type mapping utilities, `HasDataTraits`,
 *        `DataTypeDescriptor` string conversions, and `DataTypeIndexBridge`.
 */

#include "DataManager/utils/ContainerTypeIndex.hpp"
#include "DataManager/DataManagerTypes.hpp"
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
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <memory>
#include <string_view>
#include <type_traits>

using namespace Neuralyzer::TypeTraits;

namespace {

struct IncompleteTraitsMissingTypeName {
    struct DataTraits {
        using container_type = IncompleteTraitsMissingTypeName;
        using element_type = int;
        static constexpr DM_DataType dm_data_type = DM_DataType::Unknown;
        static constexpr bool is_ragged = false;
        static constexpr bool is_temporal = false;
        static constexpr bool has_entity_ids = false;
        static constexpr bool is_spatial = false;
    };
};

struct IncompleteTraitsMissingDmType {
    struct DataTraits {
        using container_type = IncompleteTraitsMissingDmType;
        using element_type = int;
        static constexpr std::string_view type_name{"Incomplete"};
        static constexpr bool is_ragged = false;
        static constexpr bool is_temporal = false;
        static constexpr bool has_entity_ids = false;
        static constexpr bool is_spatial = false;
    };
};

struct IncompleteTraitsMissingSpatial {
    struct DataTraits {
        using container_type = IncompleteTraitsMissingSpatial;
        using element_type = int;
        static constexpr std::string_view type_name{"Incomplete"};
        static constexpr DM_DataType dm_data_type = DM_DataType::Unknown;
        static constexpr bool is_ragged = false;
        static constexpr bool is_temporal = false;
        static constexpr bool has_entity_ids = false;
    };
};

}// namespace

// Tightened HasDataTraits verification
static_assert(HasDataTraits<MediaData>);
static_assert(HasDataTraits<PointData>);
static_assert(HasDataTraits<LineData>);
static_assert(HasDataTraits<MaskData>);
static_assert(HasDataTraits<AnalogTimeSeries>);
static_assert(HasDataTraits<RaggedAnalogTimeSeries>);
static_assert(HasDataTraits<DigitalEventSeries>);
static_assert(HasDataTraits<DigitalIntervalSeries>);
static_assert(HasDataTraits<TensorData>);
static_assert(!HasDataTraits<IncompleteTraitsMissingTypeName>);
static_assert(!HasDataTraits<IncompleteTraitsMissingDmType>);
static_assert(!HasDataTraits<IncompleteTraitsMissingSpatial>);

static_assert(std::is_same_v<ElementFor_t<MaskData>, Mask2D>);
static_assert(std::is_same_v<ContainerFor_t<Mask2D>, MaskData>);
static_assert(std::is_same_v<ContainerFor_t<float>, RaggedAnalogTimeSeries>);
static_assert(std::is_same_v<ElementFor_t<DigitalEventSeries>, ClockTicks>);
static_assert(std::is_same_v<ContainerFor_t<ClockTicks>, DigitalEventSeries>);
static_assert(DigitalEventSeries::DataTraits::has_entity_ids);
static_assert(!has_element_type_v<MediaData>);
static_assert(!has_element_type_v<TensorData>);

static_assert(TypeIndexMapper::containerToString<MediaData>() == "MediaData");
static_assert(TypeIndexMapper::containerToString<PointData>() == "PointData");
static_assert(TypeIndexMapper::containerToString<LineData>() == "LineData");
static_assert(TypeIndexMapper::containerToString<MaskData>() == "MaskData");
static_assert(TypeIndexMapper::containerToString<DigitalEventSeries>() == "DigitalEventSeries");
static_assert(TypeIndexMapper::containerToString<DigitalIntervalSeries>() == "DigitalIntervalSeries");
static_assert(TypeIndexMapper::containerToString<AnalogTimeSeries>() == "AnalogTimeSeries");
static_assert(TypeIndexMapper::containerToString<RaggedAnalogTimeSeries>() == "RaggedAnalogTimeSeries");
static_assert(TypeIndexMapper::containerToString<TensorData>() == "TensorData");

static_assert(containerToDmDataType<MediaData>() == DM_DataType::Media);
static_assert(containerToDmDataType<PointData>() == DM_DataType::Points);
static_assert(containerToDmDataType<LineData>() == DM_DataType::Line);
static_assert(containerToDmDataType<MaskData>() == DM_DataType::Mask);
static_assert(containerToDmDataType<DigitalEventSeries>() == DM_DataType::DigitalEvent);
static_assert(containerToDmDataType<DigitalIntervalSeries>() == DM_DataType::DigitalInterval);
static_assert(containerToDmDataType<AnalogTimeSeries>() == DM_DataType::Analog);
static_assert(containerToDmDataType<RaggedAnalogTimeSeries>() == DM_DataType::RaggedAnalog);
static_assert(containerToDmDataType<TensorData>() == DM_DataType::Tensor);

// Compile-time DataTypeDescriptor checks
static_assert(dataTypeKey(DM_DataType::Media) == "media");
static_assert(dataTypeClassName(DM_DataType::Media) == "MediaData");
static_assert(dataTypeDisplayName(DM_DataType::Media) == "Media Data");
static_assert(dataTypeKey(DM_DataType::RaggedAnalog) == "ragged_analog");
static_assert(dataTypeClassName(DM_DataType::RaggedAnalog) == "RaggedAnalogTimeSeries");
static_assert(dataTypeKey(DM_DataType::Time) == "time");
static_assert(dataTypeClassName(DM_DataType::Time) == "TimeFrame");
static_assert(dataTypeKey(DM_DataType::Unknown) == "unknown");
static_assert(dataTypeClassName(DM_DataType::Unknown) == "Unknown");
static_assert(parseDataType("media") == DM_DataType::Media);
static_assert(parseDataType("MediaData") == DM_DataType::Media);
static_assert(parseDataType("video") == DM_DataType::Media);
static_assert(parseDataType("images") == DM_DataType::Media);
static_assert(parseDataType("ragged_analog") == DM_DataType::RaggedAnalog);
static_assert(parseDataType("RaggedAnalogTimeSeries") == DM_DataType::RaggedAnalog);
static_assert(!parseDataType("unknown").has_value());
static_assert(!parseDataType("Unknown").has_value());
static_assert(!parseDataType("").has_value());

TEST_CASE("DataTypeDescriptor round-trips all DM_DataType string formats", "[datamanager][data_manager_types]") {
    for (auto const & desc: kDataTypeDescriptors) {
        CHECK(dataTypeKey(desc.type) == desc.canonical_key);
        CHECK(dataTypeClassName(desc.type) == desc.class_name);
        CHECK(dataTypeDisplayName(desc.type) == desc.display_name);
        CHECK(convert_data_type_to_string(desc.type) == desc.canonical_key);

        if (desc.type == DM_DataType::Unknown) {
            CHECK_FALSE(parseDataType(desc.canonical_key).has_value());
            CHECK_FALSE(parseDataType(desc.class_name).has_value());
            CHECK(stringToDataType(desc.canonical_key) == DM_DataType::Unknown);
        } else {
            CHECK(parseDataType(desc.canonical_key) == desc.type);
            CHECK(parseDataType(desc.class_name) == desc.type);
            CHECK(parseDataTypeName(desc.canonical_key) == desc.type);
            CHECK(parseDataTypeName(desc.class_name) == desc.type);
            CHECK(stringToDataType(desc.canonical_key) == desc.type);
        }
    }

    // Legacy JSON aliases
    CHECK(stringToDataType("video") == DM_DataType::Media);
    CHECK(stringToDataType("images") == DM_DataType::Media);
    CHECK(parseDataType("video") == DM_DataType::Media);
    CHECK(parseDataType("images") == DM_DataType::Media);

    // Strict snake_case compatibility for stringToDataType
    CHECK(stringToDataType("PointData") == DM_DataType::Unknown);
    CHECK(stringToDataType("MediaData") == DM_DataType::Unknown);
    CHECK_FALSE(parseDataType("not_a_type").has_value());
}

TEST_CASE("TypeIndexMapper resolves container types including MediaData and ragged_analog", "[datamanager][container_type_index]") {
    CHECK(TypeIndexMapper::tryStringToContainer("MaskData") == std::type_index(typeid(MaskData)));
    CHECK(TypeIndexMapper::tryStringToContainer("mask") == std::type_index(typeid(MaskData)));
    CHECK(TypeIndexMapper::tryStringToContainer("RaggedAnalogTimeSeries") == std::type_index(typeid(RaggedAnalogTimeSeries)));
    CHECK(TypeIndexMapper::tryStringToContainer("ragged_analog") == std::type_index(typeid(RaggedAnalogTimeSeries)));
    CHECK(TypeIndexMapper::tryStringToContainer("MediaData") == std::type_index(typeid(MediaData)));
    CHECK(TypeIndexMapper::tryStringToContainer("media") == std::type_index(typeid(MediaData)));
    CHECK(TypeIndexMapper::tryStringToContainer("video") == std::type_index(typeid(MediaData)));
    CHECK(TypeIndexMapper::tryStringToContainer("images") == std::type_index(typeid(MediaData)));

    CHECK_FALSE(TypeIndexMapper::tryStringToContainer("TimeFrame").has_value());
    CHECK_FALSE(TypeIndexMapper::tryStringToContainer("time").has_value());
    CHECK_FALSE(TypeIndexMapper::tryStringToContainer("unknown").has_value());
    CHECK_FALSE(TypeIndexMapper::tryStringToContainer("invalid").has_value());

    CHECK(TypeIndexMapper::containerToString(typeid(MediaData)) == "MediaData");
    CHECK(TypeIndexMapper::containerToString(typeid(RaggedAnalogTimeSeries)) == "RaggedAnalogTimeSeries");
    CHECK(TypeIndexMapper::containerToString(typeid(int)) == "Unknown");
    CHECK_FALSE(TypeIndexMapper::tryContainerToElement(typeid(MediaData)).has_value());
}

TEST_CASE("TypeIndexMapper round-trips container and element", "[datamanager][container_type_index]") {
    auto const container = TypeIndexMapper::stringToContainer("MaskData");
    auto const element = TypeIndexMapper::containerToElement(container);
    auto const back = TypeIndexMapper::elementToContainer(element);
    CHECK(back == container);
}

TEST_CASE("TypeIndexMapper reports ragged containers", "[datamanager][container_type_index]") {
    CHECK(TypeIndexMapper::isContainerRagged(typeid(MaskData)));
    CHECK(TypeIndexMapper::isContainerRagged(typeid(LineData)));
    CHECK(TypeIndexMapper::isContainerRagged(typeid(PointData)));
    CHECK(TypeIndexMapper::isContainerRagged(typeid(RaggedAnalogTimeSeries)));
    CHECK_FALSE(TypeIndexMapper::isContainerRagged(typeid(AnalogTimeSeries)));
    CHECK_FALSE(TypeIndexMapper::isContainerRagged(typeid(DigitalEventSeries)));
    CHECK_FALSE(TypeIndexMapper::isContainerRagged(typeid(DigitalIntervalSeries)));
    CHECK_FALSE(TypeIndexMapper::isContainerRagged(typeid(TensorData)));
    CHECK_FALSE(TypeIndexMapper::isContainerRagged(typeid(MediaData)));
}

TEST_CASE("dmDataTypeToContainerTypeIndex bridges all managed DM_DataType values", "[datamanager][container_type_index]") {
    constexpr std::array<DM_DataType, 9> kManagedTypes{
            DM_DataType::Media,
            DM_DataType::Points,
            DM_DataType::Mask,
            DM_DataType::Line,
            DM_DataType::Analog,
            DM_DataType::RaggedAnalog,
            DM_DataType::DigitalEvent,
            DM_DataType::DigitalInterval,
            DM_DataType::Tensor,
    };

    for (auto const dm_type: kManagedTypes) {
        auto const type_idx = tryDmDataTypeToContainerTypeIndex(dm_type);
        REQUIRE(type_idx.has_value());
        if (type_idx.has_value()) {
            auto const expected_idx = *type_idx;
            CHECK(dmDataTypeToContainerTypeIndex(dm_type) == expected_idx);
            CHECK(containerTypeIndexToDmDataType(expected_idx) == dm_type);
            CHECK(TypeIndexMapper::containerToString(expected_idx) == dataTypeClassName(dm_type));
            CHECK(TypeIndexMapper::tryStringToContainer(dataTypeKey(dm_type)) == expected_idx);
            CHECK(TypeIndexMapper::tryStringToContainer(dataTypeClassName(dm_type)) == expected_idx);
        }
    }

    CHECK(dmDataTypeToContainerTypeIndex(DM_DataType::Media) == std::type_index(typeid(MediaData)));
    CHECK_FALSE(tryDmDataTypeToContainerTypeIndex(DM_DataType::Time).has_value());
    CHECK_FALSE(tryDmDataTypeToContainerTypeIndex(DM_DataType::Unknown).has_value());
    CHECK_THROWS(dmDataTypeToContainerTypeIndex(DM_DataType::Time));
    CHECK_THROWS(dmDataTypeToContainerTypeIndex(DM_DataType::Unknown));

    // Variant helpers with MediaData
    DataTypeVariant const media_var{std::make_shared<MediaData>()};
    CHECK(variantContainerTypeIndex(media_var) == std::type_index(typeid(MediaData)));
    CHECK(variantToDmDataType(media_var) == DM_DataType::Media);
    CHECK_FALSE(variantElementCount(media_var).has_value());

    DataTypeVariant const null_media_var{std::shared_ptr<MediaData>{}};
    CHECK(variantContainerTypeIndex(null_media_var) == std::type_index(typeid(MediaData)));
    CHECK(variantToDmDataType(null_media_var) == DM_DataType::Unknown);
}

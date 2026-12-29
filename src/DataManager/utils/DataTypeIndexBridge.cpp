/// @file DataTypeIndexBridge.cpp
/// @brief Bridge DM_DataType enum values to container std::type_index.

#include "DataTypeIndexBridge.hpp"

#include "TypeTraits/DataTypeTraits.hpp"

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
#include <variant>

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

template<typename T, typename Variant>
struct IsSharedPtrInVariant : std::false_type {};

template<typename T, typename... Alts>
struct IsSharedPtrInVariant<T, std::variant<Alts...>>
    : std::bool_constant<(std::is_same_v<std::shared_ptr<T>, Alts> || ...)> {};

template<typename... Ts>
consteval bool verifyManagedContainers(ContainerTypeList<Ts...>) noexcept {
    static_assert(sizeof...(Ts) == std::variant_size_v<DataTypeVariant>,
                  "ManagedContainers must cover every DataTypeVariant alternative");
    static_assert((IsSharedPtrInVariant<Ts, DataTypeVariant>::value && ...),
                  "Every ManagedContainers type must match a DataTypeVariant alternative");
    static_assert((HasDataTraits<Ts> && ...),
                  "Every managed container must satisfy HasDataTraits");
    static_assert(((dataTypeClassName(containerToDmDataType<Ts>()) == containerToString<Ts>()) && ...),
                  "DataTypeDescriptor::class_name must match Container::DataTraits::type_name");
    return true;
}

static_assert(verifyManagedContainers(ManagedContainers{}));

template<typename... Ts>
[[nodiscard]] std::optional<std::type_index> dmToTypeIndexImpl(
        ContainerTypeList<Ts...>,
        DM_DataType const type) noexcept {
    std::optional<std::type_index> result;
    auto const try_match = [&]<typename T>() noexcept {
        if (type == containerToDmDataType<T>()) {
            result = std::type_index(typeid(T));
            return true;
        }
        return false;
    };
    (try_match.template operator()<Ts>() || ...);
    return result;
}

template<typename... Ts>
[[nodiscard]] std::optional<DM_DataType> typeIndexToDmImpl(
        ContainerTypeList<Ts...>,
        std::type_index const container_type) noexcept {
    std::optional<DM_DataType> result;
    auto const try_match = [&]<typename T>() noexcept {
        if (container_type == typeid(T)) {
            result = containerToDmDataType<T>();
            return true;
        }
        return false;
    };
    (try_match.template operator()<Ts>() || ...);
    return result;
}

}// namespace

std::optional<std::type_index> tryDmDataTypeToContainerTypeIndex(DM_DataType type) noexcept {
    return dmToTypeIndexImpl(ManagedContainers{}, type);
}

std::type_index dmDataTypeToContainerTypeIndex(DM_DataType type) {
    if (auto const mapped = tryDmDataTypeToContainerTypeIndex(type)) {
        return *mapped;
    }
    throw std::runtime_error(
            "dmDataTypeToContainerTypeIndex: unsupported DM_DataType for container mapping");
}

std::optional<DM_DataType> containerTypeIndexToDmDataType(std::type_index container_type) noexcept {
    return typeIndexToDmImpl(ManagedContainers{}, container_type);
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
                static_assert(HasDataTraits<T>,
                              "All DataTypeVariant container types must satisfy HasDataTraits");
                return dm_data_type_v<T>;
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

/// @file DataManagerTemporalSubset.cpp
/// @brief Implementation of type-erased temporal subset utilities.

#include "DataManagerTemporalSubset.hpp"

#include "DataManager/DataManager.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "RaggedTimeSeries/RaggedTimeSeries.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>

namespace {

template<typename T>
[[nodiscard]] constexpr bool isUnsupportedTemporalSubsetType() {
    return std::is_same_v<T, MediaData> || std::is_same_v<T, TensorData>;
}

[[nodiscard]] std::optional<DataTypeVariant>
createTemporalSubsetImpl(DataTypeVariant const & source,
                         TimeFrameInterval const & interval,
                         std::string & error_message) {
    return std::visit(
            [&](auto const & ptr) -> std::optional<DataTypeVariant> {
                using T = std::decay_t<decltype(*ptr)>;

                if (!ptr) {
                    error_message = "createTemporalSubset: source holds a null shared_ptr";
                    spdlog::warn("{}", error_message);
                    return std::nullopt;
                }

                if constexpr (isUnsupportedTemporalSubsetType<T>()) {
                    error_message =
                            "createTemporalSubset: temporal subset is not supported for " +
                            std::string(typeid(T).name()) + " in v1";
                    spdlog::warn("{}", error_message);
                    return std::nullopt;
                } else if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    return AnalogTimeSeries::createView(ptr, interval.start, interval.end);
                } else if constexpr (std::is_same_v<T, DigitalEventSeries>) {
                    if (ptr->storesRelativeTimes()) {
                        error_message =
                                "createTemporalSubset: relative-time DigitalEventSeries does not support TimeFrameIndex subsetting";
                        spdlog::warn("{}", error_message);
                        return std::nullopt;
                    }
                    return DigitalEventSeries::createView(ptr, interval.start, interval.end);
                } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
                    return DigitalIntervalSeries::createView(
                            ptr,
                            interval.start,
                            interval.end);
                } else if constexpr (std::is_same_v<T, MaskData> ||
                                     std::is_same_v<T, LineData> ||
                                     std::is_same_v<T, PointData> ||
                                     std::is_same_v<T, RaggedAnalogTimeSeries>) {
                    if (auto const tf = ptr->getTimeFrame();
                        tf && tf->getTotalFrameCount() > 0) {
                        int const frame_count = tf->getTotalFrameCount();
                        if (interval.end.getValue() < 0 || interval.start.getValue() >= frame_count) {
                            return T::createView(ptr, ClockTicks{1}, ClockTicks{0});
                        }
                        TimeFrameIndex const clamped_start{
                                std::max<std::int64_t>(0, interval.start.getValue())};
                        TimeFrameIndex const clamped_end{
                                std::min<std::int64_t>(frame_count - 1, interval.end.getValue())};
                        return T::createView(
                                ptr,
                                tf->getTimeAtIndex(clamped_start),
                                tf->getTimeAtIndex(clamped_end));
                    }
                    return T::createView(
                            ptr,
                            ClockTicks{interval.start.getValue()},
                            ClockTicks{interval.end.getValue()});
                } else {
                    error_message =
                            "createTemporalSubset: unhandled data type " +
                            std::string(typeid(T).name());
                    spdlog::warn("{}", error_message);
                    return std::nullopt;
                }
            },
            source);
}

}// namespace

std::optional<DataTypeVariant>
createTemporalSubset(DataTypeVariant const & source,
                     TimeFrameIndex time,
                     std::string & error_message) {
    return createTemporalSubset(source, TimeFrameInterval{time, time}, error_message);
}

std::optional<DataTypeVariant>
createTemporalSubset(DataTypeVariant const & source,
                     TimeFrameInterval interval,
                     std::string & error_message) {
    if (interval.start > interval.end) {
        error_message = "createTemporalSubset: interval.start must be <= interval.end";
        spdlog::warn("{}", error_message);
        return std::nullopt;
    }

    return createTemporalSubsetImpl(source, interval, error_message);
}

std::optional<DataTypeVariant>
createTemporalSubset(DataManager & dm,
                     std::string const & key,
                     TimeFrameInterval interval,
                     std::string & error_message) {
    auto const variant = dm.getDataVariant(key);
    if (!variant.has_value()) {
        error_message = "createTemporalSubset: no data at key '" + key + "'";
        spdlog::warn("{}", error_message);
        return std::nullopt;
    }

    return createTemporalSubset(variant.value(), interval, error_message);
}

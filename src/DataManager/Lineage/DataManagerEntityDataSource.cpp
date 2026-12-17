/**
 * @file DataManagerEntityDataSource.cpp
 * @brief Implementation of DataManagerEntityDataSource with O(log N) binary-search lookups
 */
#include "Lineage/DataManagerEntityDataSource.hpp"
#include "DataManager.hpp"

#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/ClockTicks.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <ranges>
#include <span>

namespace Neuralyzer::Lineage {

namespace {

/**
 * @brief O(log T) + O(1) random-access lookup of the @p local_index-th EntityId at @p time.
 */
template<typename T>
[[nodiscard]] std::optional<EntityId> getEntityIdAtLocalIndex(
        T const & data,
        TimeFrameIndex time,
        std::size_t local_index) {
    auto const ids_range = data.getEntityIdsAtTime(time);
    auto const count = static_cast<std::size_t>(std::ranges::size(ids_range));
    if (local_index >= count) {
        return std::nullopt;
    }
    return ids_range[static_cast<std::ptrdiff_t>(local_index)];
}

/**
 * @brief Collect all EntityIds at @p time for a RaggedTimeSeries in O(log T + k).
 */
template<typename T>
[[nodiscard]] std::vector<EntityId> collectEntityIdsAtTime(
        T const & data,
        TimeFrameIndex time) {
    auto const ids_range = data.getEntityIdsAtTime(time);
    auto const count = static_cast<std::size_t>(std::ranges::size(ids_range));
    std::vector<EntityId> result;
    result.reserve(count);
    for (EntityId const id: ids_range) {
        result.push_back(id);
    }
    return result;
}

/**
 * @brief Count elements at @p time for a RaggedTimeSeries in O(log T) (zero element loop).
 */
template<typename T>
[[nodiscard]] std::size_t countElementsAtTime(T const & data, TimeFrameIndex time) {
    return static_cast<std::size_t>(std::ranges::size(data.getEntityIdsAtTime(time)));
}

/**
 * @brief Extract all EntityIds from a RaggedTimeSeries without touching geometry payloads.
 */
template<typename T>
[[nodiscard]] std::unordered_set<EntityId> extractEntityIdsFromRagged(T const & data) {
    std::unordered_set<EntityId> result;
    auto const & cache = data.getStorageCache();
    if (cache.isValid()) {
        result.reserve(cache.cache_size);
        for (std::size_t i = 0; i < cache.cache_size; ++i) {
            result.insert(cache.getEntityId(i));
        }
        return result;
    }

    auto const view = data.elementsView();
    result.reserve(static_cast<std::size_t>(std::ranges::size(view)));
    for (auto const elem: view) {
        result.insert(elem.id());
    }
    return result;
}

/**
 * @brief Extract all EntityIds from DigitalEventSeries / DigitalIntervalSeries directly
 *        from stored EntityIds (no TimeFrame dependency or ClockTicks conversion).
 */
template<typename T>
[[nodiscard]] std::unordered_set<EntityId> extractStoredEntityIds(T const & data) {
    std::unordered_set<EntityId> result;
    std::size_t const n = data.size();
    result.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        result.insert(data.getStoredEntityId(i));
    }
    return result;
}

/**
 * @brief O(log N) equal_range over sorted DigitalEventSeries storage indices matching @p time.
 */
[[nodiscard]] std::pair<std::size_t, std::size_t> findEventIndexRangeAtTime(
        DigitalEventSeries const & series,
        TimeFrameIndex time) {
    std::size_t const n = series.size();
    if (n == 0) {
        return {0, 0};
    }

    auto const idx_range = std::views::iota(std::size_t{0}, n);
    if (series.storesRelativeTimes()) {
        ClockTicks const target_ticks{time.getValue()};
        auto const eq = std::ranges::equal_range(
                idx_range, target_ticks, {}, [&](std::size_t idx) {
                    return series.getStoredRelativeEvent(idx);
                });
        auto const lo = static_cast<std::size_t>(std::ranges::distance(idx_range.begin(), eq.begin()));
        auto const hi = static_cast<std::size_t>(std::ranges::distance(idx_range.begin(), eq.end()));
        return {lo, hi};
    }

    auto const eq = std::ranges::equal_range(
            idx_range, time, {}, [&](std::size_t idx) {
                return series.getStoredEvent(idx);
            });
    auto const lo = static_cast<std::size_t>(std::ranges::distance(idx_range.begin(), eq.begin()));
    auto const hi = static_cast<std::size_t>(std::ranges::distance(idx_range.begin(), eq.end()));
    return {lo, hi};
}

/**
 * @brief Pure O(log N) stabbing lookup on a Disjoint DigitalIntervalSeries (sorted by start and end).
 */
[[nodiscard]] std::optional<std::size_t> findDisjointIntervalContaining(
        DigitalIntervalSeries const & series,
        TimeFrameIndex time) {
    std::size_t const n = series.size();
    if (n == 0) {
        return std::nullopt;
    }

    auto const idx_range = std::views::iota(std::size_t{0}, n);
    auto const hi_it = std::ranges::upper_bound(
            idx_range, time, {}, [&](std::size_t idx) {
                return series.getStoredInterval(idx).start;
            });
    auto const hi = static_cast<std::size_t>(std::ranges::distance(idx_range.begin(), hi_it));
    if (hi == 0) {
        return std::nullopt;
    }

    std::size_t const cand = hi - 1U;
    if (series.getStoredInterval(cand).end >= time) {
        return cand;
    }
    return std::nullopt;
}

}// anonymous namespace

DataManagerEntityDataSource::DataManagerEntityDataSource(DataManager * dm)
    : _dm(dm) {
}

std::pair<std::size_t, std::size_t> DataManagerEntityDataSource::getOverlappingCandidateBounds(
        std::string const & data_key,
        DigitalIntervalSeries const & series,
        TimeFrameIndex time) const {
    std::size_t const n = series.size();
    if (n == 0) {
        return {0, 0};
    }
    if (series.isLazy()) {
        return {0, n};
    }

    auto const idx_range = std::views::iota(std::size_t{0}, n);
    auto const hi_it = std::ranges::upper_bound(
            idx_range, time, {}, [&](std::size_t idx) {
                return series.getStoredInterval(idx).start;
            });
    auto const hi = static_cast<std::size_t>(std::ranges::distance(idx_range.begin(), hi_it));
    if (hi == 0) {
        return {0, 0};
    }

    std::scoped_lock const lock(_cache_mutex);
    OverlappingIntervalCache & entry = _overlapping_cache[data_key];
    if (entry.series_ptr != &series || entry.version != series.version() || entry.size != n) {
        entry.series_ptr = &series;
        entry.version = series.version();
        entry.size = n;
        entry.prefix_max_end.resize(n, TimeFrameIndex{0});
        TimeFrameIndex running_max = series.getStoredInterval(0).end;
        entry.prefix_max_end[0] = running_max;
        for (std::size_t i = 1; i < n; ++i) {
            TimeFrameIndex const e = series.getStoredInterval(i).end;
            if (e > running_max) {
                running_max = e;
            }
            entry.prefix_max_end[i] = running_max;
        }
    }

    std::span<TimeFrameIndex const> const prefix_span(entry.prefix_max_end.data(), hi);
    auto const lo_it = std::ranges::lower_bound(prefix_span, time);
    auto const lo = static_cast<std::size_t>(std::ranges::distance(prefix_span.begin(), lo_it));
    return {lo, hi};
}

std::vector<EntityId> DataManagerEntityDataSource::getEntityIds(
        std::string const & data_key,
        TimeFrameIndex time,
        std::size_t local_index) const {
    if (!_dm) {
        return {};
    }

    DM_DataType const type = _dm->getType(data_key);

    switch (type) {
        case DM_DataType::Line:
            if (auto const data = _dm->getData<LineData>(data_key)) {
                if (auto const id = getEntityIdAtLocalIndex(*data, time, local_index)) {
                    return {*id};
                }
            }
            break;

        case DM_DataType::Mask:
            if (auto const data = _dm->getData<MaskData>(data_key)) {
                if (auto const id = getEntityIdAtLocalIndex(*data, time, local_index)) {
                    return {*id};
                }
            }
            break;

        case DM_DataType::Points:
            if (auto const data = _dm->getData<PointData>(data_key)) {
                if (auto const id = getEntityIdAtLocalIndex(*data, time, local_index)) {
                    return {*id};
                }
            }
            break;

        case DM_DataType::DigitalEvent:
            if (auto const data = _dm->getData<DigitalEventSeries>(data_key)) {
                auto const [lo, hi] = findEventIndexRangeAtTime(*data, time);
                if (local_index < (hi - lo)) {
                    return {data->getStoredEntityId(lo + local_index)};
                }
            }
            break;

        case DM_DataType::DigitalInterval:
            if (auto const data = _dm->getData<DigitalIntervalSeries>(data_key)) {
                if (data->layout() == IntervalLayout::Disjoint && !data->isLazy()) {
                    if (local_index == 0) {
                        if (auto const idx = findDisjointIntervalContaining(*data, time)) {
                            return {data->getStoredEntityId(*idx)};
                        }
                    }
                } else {
                    auto const [lo, hi] = getOverlappingCandidateBounds(data_key, *data, time);
                    std::size_t match_ord = 0;
                    for (std::size_t i = lo; i < hi; ++i) {
                        TimeFrameInterval const iv = data->getStoredInterval(i);
                        if (iv.start <= time && time <= iv.end) {
                            if (match_ord == local_index) {
                                return {data->getStoredEntityId(i)};
                            }
                            ++match_ord;
                        }
                    }
                }
            }
            break;

        case DM_DataType::Video:
        case DM_DataType::Images:
        case DM_DataType::Analog:
        case DM_DataType::RaggedAnalog:
        case DM_DataType::Tensor:
        case DM_DataType::Time:
        case DM_DataType::Unknown:
            break;
    }

    return {};
}

std::vector<EntityId> DataManagerEntityDataSource::getAllEntityIdsAtTime(
        std::string const & data_key,
        TimeFrameIndex time) const {
    if (!_dm) {
        return {};
    }

    DM_DataType const type = _dm->getType(data_key);

    switch (type) {
        case DM_DataType::Line:
            if (auto const data = _dm->getData<LineData>(data_key)) {
                return collectEntityIdsAtTime(*data, time);
            }
            break;

        case DM_DataType::Mask:
            if (auto const data = _dm->getData<MaskData>(data_key)) {
                return collectEntityIdsAtTime(*data, time);
            }
            break;

        case DM_DataType::Points:
            if (auto const data = _dm->getData<PointData>(data_key)) {
                return collectEntityIdsAtTime(*data, time);
            }
            break;

        case DM_DataType::DigitalEvent:
            if (auto const data = _dm->getData<DigitalEventSeries>(data_key)) {
                auto const [lo, hi] = findEventIndexRangeAtTime(*data, time);
                std::vector<EntityId> result;
                result.reserve(hi - lo);
                for (std::size_t i = lo; i < hi; ++i) {
                    result.push_back(data->getStoredEntityId(i));
                }
                return result;
            }
            break;

        case DM_DataType::DigitalInterval:
            if (auto const data = _dm->getData<DigitalIntervalSeries>(data_key)) {
                if (data->layout() == IntervalLayout::Disjoint && !data->isLazy()) {
                    if (auto const idx = findDisjointIntervalContaining(*data, time)) {
                        return {data->getStoredEntityId(*idx)};
                    }
                    return {};
                }
                auto const [lo, hi] = getOverlappingCandidateBounds(data_key, *data, time);
                std::vector<EntityId> result;
                for (std::size_t i = lo; i < hi; ++i) {
                    TimeFrameInterval const iv = data->getStoredInterval(i);
                    if (iv.start <= time && time <= iv.end) {
                        result.push_back(data->getStoredEntityId(i));
                    }
                }
                return result;
            }
            break;

        case DM_DataType::Video:
        case DM_DataType::Images:
        case DM_DataType::Analog:
        case DM_DataType::RaggedAnalog:
        case DM_DataType::Tensor:
        case DM_DataType::Time:
        case DM_DataType::Unknown:
            break;
    }

    return {};
}

std::unordered_set<EntityId> DataManagerEntityDataSource::getAllEntityIds(
        std::string const & data_key) const {
    if (!_dm) {
        return {};
    }

    DM_DataType const type = _dm->getType(data_key);

    switch (type) {
        case DM_DataType::Line:
            if (auto const data = _dm->getData<LineData>(data_key)) {
                return extractEntityIdsFromRagged(*data);
            }
            break;

        case DM_DataType::Mask:
            if (auto const data = _dm->getData<MaskData>(data_key)) {
                return extractEntityIdsFromRagged(*data);
            }
            break;

        case DM_DataType::Points:
            if (auto const data = _dm->getData<PointData>(data_key)) {
                return extractEntityIdsFromRagged(*data);
            }
            break;

        case DM_DataType::DigitalEvent:
            if (auto const data = _dm->getData<DigitalEventSeries>(data_key)) {
                return extractStoredEntityIds(*data);
            }
            break;

        case DM_DataType::DigitalInterval:
            if (auto const data = _dm->getData<DigitalIntervalSeries>(data_key)) {
                return extractStoredEntityIds(*data);
            }
            break;

        case DM_DataType::Video:
        case DM_DataType::Images:
        case DM_DataType::Analog:
        case DM_DataType::RaggedAnalog:
        case DM_DataType::Tensor:
        case DM_DataType::Time:
        case DM_DataType::Unknown:
            break;
    }

    return {};
}

std::size_t DataManagerEntityDataSource::getElementCount(
        std::string const & data_key,
        TimeFrameIndex time) const {
    if (!_dm) {
        return 0;
    }

    DM_DataType const type = _dm->getType(data_key);

    switch (type) {
        case DM_DataType::RaggedAnalog:
            if (auto const data = _dm->getData<RaggedAnalogTimeSeries>(data_key)) {
                return data->getDataAtTime(time).size();
            }
            break;

        case DM_DataType::Mask:
            if (auto const data = _dm->getData<MaskData>(data_key)) {
                return countElementsAtTime(*data, time);
            }
            break;

        case DM_DataType::Line:
            if (auto const data = _dm->getData<LineData>(data_key)) {
                return countElementsAtTime(*data, time);
            }
            break;

        case DM_DataType::Points:
            if (auto const data = _dm->getData<PointData>(data_key)) {
                return countElementsAtTime(*data, time);
            }
            break;

        case DM_DataType::DigitalEvent:
            if (auto const data = _dm->getData<DigitalEventSeries>(data_key)) {
                auto const [lo, hi] = findEventIndexRangeAtTime(*data, time);
                return hi - lo;
            }
            break;

        case DM_DataType::DigitalInterval:
            if (auto const data = _dm->getData<DigitalIntervalSeries>(data_key)) {
                if (data->layout() == IntervalLayout::Disjoint && !data->isLazy()) {
                    return findDisjointIntervalContaining(*data, time).has_value() ? 1U : 0U;
                }
                auto const [lo, hi] = getOverlappingCandidateBounds(data_key, *data, time);
                std::size_t count = 0;
                for (std::size_t i = lo; i < hi; ++i) {
                    TimeFrameInterval const iv = data->getStoredInterval(i);
                    if (iv.start <= time && time <= iv.end) {
                        ++count;
                    }
                }
                return count;
            }
            break;

        case DM_DataType::Video:
        case DM_DataType::Images:
        case DM_DataType::Analog:
        case DM_DataType::Tensor:
        case DM_DataType::Time:
            return 1;

        case DM_DataType::Unknown:
            break;
    }

    return 0;
}

}// namespace Neuralyzer::Lineage

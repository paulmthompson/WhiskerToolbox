#ifndef TIME_SERIES_CONCEPTS_HPP
#define TIME_SERIES_CONCEPTS_HPP

/**
 * @file TimeSeriesConcepts.hpp
 * @brief C++20 concepts and helpers for unified time-series element types.
 *
 * Defines element-level concepts across both storage-index (`TimeFrameIndex`) and physical
 * clock-tick (`ClockTicks`) element representations so generic filters and algorithms can
 * extract timestamps, `EntityId`s, and payload values uniformly without coupling to concrete
 * container types.
 *
 * ## Element Type Hierarchy
 *
 * - Storage-index elements (`TimeSeriesElement`, `.time() -> TimeFrameIndex`):
 *   - Entity-bearing (`EntityElement`): `EventWithId`, `IntervalWithId`, `RaggedElement<TData, true>`
 *   - Value-only (`ValueElement`): `AnalogTimeSeries::TimeValuePoint`, `RaggedAnalogTimeSeries::FlatElement`
 * - Physical clock-tick elements (`ClockTimeSeriesElement`, `.time() -> ClockTicks`):
 *   - Entity-bearing (`ClockEntityElement`): `ClockTicksWithId` (`DigitalEventSeries::view()`),
 *     `ClockTicksIntervalWithId` (`DigitalIntervalSeries::view()`)
 *   - Value-only (`ClockValueElement`): `AnalogTimeSeries::ClockTicksValuePoint`
 * - Coordinate-agnostic identity (`EntityIdElement`, `.id() -> EntityId`): refined by both
 *   `EntityElement` and `ClockEntityElement`.
 *
 * @note Owns element-level concepts and predicates only; container-capability concepts live
 *       in `ContainerConcepts.hpp`. Non-element-iterable containers (`MediaData`, `TensorData`)
 *       intentionally do not produce `TimeSeriesElement` views.
 */

#include "Entity/EntityTypes.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <concepts>
#include <type_traits>
#include <unordered_set>

namespace Neuralyzer::Concepts {

/**
 * @brief Concept for elements that expose an `EntityId` regardless of time coordinate system.
 */
template<typename T>
concept EntityIdElement = requires(T const & t) {
    { t.id() } -> std::convertible_to<EntityId>;
};

/**
 * @brief Concept for storage-index time-series element types (`t.time() -> TimeFrameIndex`).
 */
template<typename T>
concept TimeSeriesElement = requires(T const & t) {
    { t.time() } -> std::convertible_to<TimeFrameIndex>;
};

/**
 * @brief Concept for entity-bearing storage-index time-series element types.
 */
template<typename T>
concept EntityElement = TimeSeriesElement<T> && EntityIdElement<T>;

/**
 * @brief Concept for value-bearing storage-index time-series element types.
 */
template<typename T, typename V>
concept ValueElement = TimeSeriesElement<T> && requires(T const & t) {
    { t.value() } -> std::convertible_to<V>;
};

/**
 * @brief Concept for storage-index elements exposing both `EntityId` and typed value.
 */
template<typename T, typename V>
concept FullElement = EntityElement<T> && ValueElement<T, V>;

/**
 * @brief Concept for physical clock-tick time-series element types (`t.time() -> ClockTicks`).
 */
template<typename T>
concept ClockTimeSeriesElement = requires(T const & t) {
    { t.time() } -> std::convertible_to<ClockTicks>;
};

/**
 * @brief Concept for entity-bearing physical clock-tick time-series element types.
 */
template<typename T>
concept ClockEntityElement = ClockTimeSeriesElement<T> && EntityIdElement<T>;

/**
 * @brief Concept for value-bearing physical clock-tick time-series element types.
 */
template<typename T, typename V>
concept ClockValueElement = ClockTimeSeriesElement<T> && requires(T const & t) {
    { t.value() } -> std::convertible_to<V>;
};

/**
 * @brief Concept for clock-tick elements exposing both `EntityId` and typed value.
 */
template<typename T, typename V>
concept ClockFullElement = ClockEntityElement<T> && ClockValueElement<T, V>;

// ========== Type Traits for Concept Detection ==========

/**
 * @brief Type trait to check if a type satisfies `TimeSeriesElement`.
 */
template<typename T>
struct is_time_series_element : std::bool_constant<TimeSeriesElement<T>> {};

template<typename T>
inline constexpr bool is_time_series_element_v = is_time_series_element<T>::value;

/**
 * @brief Type trait to check if a type satisfies `EntityElement`.
 */
template<typename T>
struct is_entity_element : std::bool_constant<EntityElement<T>> {};

template<typename T>
inline constexpr bool is_entity_element_v = is_entity_element<T>::value;

// ========== Concept-Based Utility Functions ==========

/**
 * @brief Extract storage `TimeFrameIndex` from any `TimeSeriesElement`.
 */
template<TimeSeriesElement T>
[[nodiscard]] constexpr TimeFrameIndex getTime(T const & elem) {
    return elem.time();
}

/**
 * @brief Extract physical `ClockTicks` from any `ClockTimeSeriesElement`.
 */
template<ClockTimeSeriesElement T>
[[nodiscard]] constexpr ClockTicks getTime(T const & elem) {
    return elem.time();
}

/**
 * @brief Extract `EntityId` from any `EntityIdElement` (storage-index or clock-tick).
 */
template<EntityIdElement T>
[[nodiscard]] constexpr EntityId getEntityId(T const & elem) {
    return elem.id();
}

/**
 * @brief Check if a storage-index element's time is within inclusive `[start, end]`.
 */
template<TimeSeriesElement T>
[[nodiscard]] constexpr bool isInTimeRange(
        T const & elem,
        TimeFrameIndex start,
        TimeFrameIndex end) {
    auto const time = elem.time();
    return time >= start && time <= end;
}

/**
 * @brief Check if a clock-tick element's time is within inclusive `[start, end]`.
 */
template<ClockTimeSeriesElement T>
[[nodiscard]] constexpr bool isInClockTimeRange(
        T const & elem,
        ClockTicks start,
        ClockTicks end) {
    auto const time = elem.time();
    return time >= start && time <= end;
}

/**
 * @brief Check if an `EntityIdElement`'s `EntityId` is present in @p ids.
 */
template<EntityIdElement T>
[[nodiscard]] bool isInEntitySet(
        T const & elem,
        std::unordered_set<EntityId> const & ids) {
    return ids.contains(elem.id());
}

}// namespace Neuralyzer::Concepts

#endif// TIME_SERIES_CONCEPTS_HPP

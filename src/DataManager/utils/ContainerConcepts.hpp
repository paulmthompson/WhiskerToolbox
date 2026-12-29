/**
 * @file ContainerConcepts.hpp
 * @brief Structural C++20 concepts for data container capabilities.
 *
 * Captures behavioral container capabilities (element iteration, 2D canvas dimensions,
 * overwrite-merge, physical `ClockTicks` window views, and deep materialization) directly
 * from member expressions so generic `DataManager` utilities and commands constrain on
 * positive capabilities rather than repeating ad-hoc `std::is_same_v` container lists.
 *
 * @note Owns structural container-level concepts only; compile-time intrusive metadata
 *       lives in `TypeTraits/DataTypeTraits.hpp`, and element-level concepts live in
 *       `TimeSeriesConcepts.hpp`.
 */
#ifndef NEURALYZER_CONTAINER_CONCEPTS_HPP
#define NEURALYZER_CONTAINER_CONCEPTS_HPP

#include "CoreGeometry/ImageSize.hpp"
#include "Observer/Observer_Data.hpp"
#include "TimeFrame/ClockTicks.hpp"

#include <concepts>
#include <cstddef>
#include <memory>
#include <optional>

namespace Neuralyzer::Concepts {

/**
 * @brief Concept for containers that expose an `elements()` range.
 */
template<typename T>
concept HasElements = requires(T const & t) {
    { t.elements() };
};

/**
 * @brief Concept for containers carrying a 2D image canvas size (`getImageSize()`).
 */
template<typename T>
concept HasImageSize = requires(T const & t) {
    { t.getImageSize() } -> std::convertible_to<ImageSize>;
};

/**
 * @brief Concept for spatial containers whose canvas dimensions can be set or rescaled.
 */
template<typename T>
concept MutableImageSizeContainer = HasImageSize<T> && requires(T & t, ImageSize size) {
    { t.setImageSize(size) };
    { t.changeImageSize(size) };
};

/**
 * @brief Concept for containers supporting in-place overwrite-merge into another instance.
 */
template<typename T>
concept MergeOverwriteCapable = requires(T const & source, T & target) {
    {
        source.mergeOverwriteTo(target, NotifyObservers::Yes)
    } -> std::same_as<std::optional<std::size_t>>;
};

/**
 * @brief Concept for containers supporting zero-copy physical `ClockTicks` window views.
 */
template<typename T>
concept ClockTicksViewableContainer = requires(
        std::shared_ptr<T> source,
        ClockTicks start,
        ClockTicks end) {
    { T::createView(source, start, end) } -> std::same_as<std::shared_ptr<T>>;
};

/**
 * @brief Concept for containers supporting deep-copy materialization via `materialize()`.
 */
template<typename T>
concept MaterializableContainer = requires(T const & t) {
    { t.materialize() };
};

}// namespace Neuralyzer::Concepts

#endif// NEURALYZER_CONTAINER_CONCEPTS_HPP

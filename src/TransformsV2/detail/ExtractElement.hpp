#ifndef NEURALYZER_V2_DETAIL_EXTRACT_ELEMENT_HPP
#define NEURALYZER_V2_DETAIL_EXTRACT_ELEMENT_HPP

#include "TimeFrame/TimeFrameIndex.hpp"

#include <tuple>
#include <type_traits>

namespace Neuralyzer::Transforms::V2 {

// ============================================================================
// Helpers to Extract Time and Payload Data from Container / View Elements
// ============================================================================

/**
 * @brief Extract the `TimeFrameIndex` from a container or lazy-view element.
 *
 * Supports:
 * - Concept-compliant elements (`RaggedElement`, `FlatElement`, `TimeValuePoint`, etc. via `.time()`)
 * - Pair-like elements (`std::pair<TimeFrameIndex, T>` via `.first`)
 * - Tuple-like elements (`std::tuple<TimeFrameIndex, ...>` via `std::get<0>()`)
 */
template<typename IterValue>
[[nodiscard]] TimeFrameIndex extractTime(IterValue const & iter_value) {
    if constexpr (requires { iter_value.time(); }) {
        return iter_value.time();
    } else if constexpr (requires { iter_value.first; }) {
        return iter_value.first;
    } else if constexpr (requires { std::get<0>(iter_value); }) {
        return std::get<0>(iter_value);
    } else {
        static_assert(sizeof(IterValue) == 0,
                      "Cannot extract TimeFrameIndex from iterator element");
    }
}

/**
 * @brief Extract the payload data reference/value from a container or lazy-view element.
 *
 * Supports:
 * - `RaggedTimeSeries::elements()` (`RaggedElement::data()` returning `TData const &`)
 * - `ValueElement` types (`TimeValuePoint::value()`, `FlatElement::value()`)
 * - `std::pair<TimeFrameIndex, std::reference_wrapper<T const>>` / `std::pair<TimeFrameIndex, T>`
 * - Direct element values
 */
template<typename IterValue, typename ElementType>
decltype(auto) extractElement(IterValue const & iter_value) {
    if constexpr (requires { iter_value.data(); }) {
        return iter_value.data();
    } else if constexpr (requires { iter_value.value(); }) {
        return iter_value.value();
    } else if constexpr (requires { iter_value.second; }) {
        if constexpr (requires { iter_value.second.get(); }) {
            return iter_value.second.get();
        } else {
            return iter_value.second;
        }
    } else {
        return iter_value;
    }
}

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_DETAIL_EXTRACT_ELEMENT_HPP
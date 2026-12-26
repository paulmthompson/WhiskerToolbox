#ifndef NEURALYZER_V2_CONTAINER_TRANSFORM_HPP
#define NEURALYZER_V2_CONTAINER_TRANSFORM_HPP

#include "core/ElementRegistry.hpp"
#include "detail/ExtractElement.hpp"// extractElement
#include "extension/ElementTransform.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

namespace Neuralyzer::Transforms::V2 {


// ============================================================================
// Container Transform Helpers
// ============================================================================

/**
 * @brief Apply element transform to a ragged container
 * 
 * Automatically lifts an element-level transform (e.g., Mask2D → float) to
 * operate on a ragged container (e.g., MaskData → RaggedAnalogTimeSeries).
 * 
 * Uses std::ranges to preserve the ragged structure (multiple values per time).
 * 
 * @tparam InContainer Input container type (e.g., MaskData)
 * @tparam OutContainer Output container type (e.g., RaggedAnalogTimeSeries)
 * @tparam InElement Input element type (e.g., Mask2D)
 * @tparam OutElement Output element type (e.g., float)
 * @tparam Params Parameter type for the transform
 * 
 * @param input Input container
 * @param transform_name Name of registered transform
 * @param params Parameters for the transform
 * @return Shared pointer to output container
 */
template<typename InContainer, typename OutContainer, typename InElement, typename OutElement, typename Params>
    requires Neuralyzer::TypeTraits::RaggedContainer<InContainer> &&
             std::is_same_v<Neuralyzer::TypeTraits::ElementFor_t<InContainer>, InElement>
std::shared_ptr<OutContainer> applyElementTransform(
        InContainer const & input,
        std::string const & transform_name,
        Params const & params) {
    auto & registry = ElementRegistry::instance();

    // Create output container
    auto output = std::make_shared<OutContainer>();
    output->setTimeFrame(input.getTimeFrame());

    // Transform each element using zero-copy elements()
    for (auto const & elem: input.elements()) {
        // Extract the actual data using our helper
        InElement const & data = extractElement<decltype(elem), InElement>(elem);

        // Transform it
        auto result = registry.execute<InElement, OutElement, Params>(
                transform_name, data, params);

        auto const time = extractTime(elem);

        // Add to output
        output->addAtTime(time, std::move(result), NotifyObservers::No);
    }

    return output;
}

/**
 * @brief Apply element transform to a ragged container (no params version)
 */
template<typename InContainer, typename OutContainer, typename InElement, typename OutElement>
    requires Neuralyzer::TypeTraits::RaggedContainer<InContainer> &&
             std::is_same_v<Neuralyzer::TypeTraits::ElementFor_t<InContainer>, InElement>
std::shared_ptr<OutContainer> applyElementTransform(
        InContainer const & input,
        std::string const & transform_name) {
    return applyElementTransform<InContainer, OutContainer, InElement, OutElement, NoParams>(
            input, transform_name, NoParams{});
}

/**
 * @brief Apply time-grouped transform to reduce ragged time series
 * 
 * Applies a transform that operates on all values at each time point,
 * typically reducing multiple values to fewer values (e.g., sum reduction).
 * 
 * Example: RaggedAnalogTimeSeries → AnalogTimeSeries (many floats per time → one float per time)
 * 
 * @tparam InContainer Input container type (e.g., RaggedAnalogTimeSeries)
 * @tparam OutContainer Output container type (e.g., AnalogTimeSeries)
 * @tparam InElement Input element type (e.g., float)
 * @tparam OutElement Output element type (e.g., float)
 * @tparam Params Parameter type for the transform
 * 
 * @param input Input container
 * @param transform_name Name of registered time-grouped transform
 * @param params Parameters for the transform
 * @return Shared pointer to output container
 */
template<typename InContainer, typename OutContainer, typename InElement, typename OutElement, typename Params>
    requires Neuralyzer::TypeTraits::RaggedContainer<InContainer> &&
             std::is_same_v<Neuralyzer::TypeTraits::ElementFor_t<InContainer>, InElement>
std::shared_ptr<OutContainer> applyTimeGroupedTransform(
        InContainer const & input,
        std::string const & transform_name,
        Params const & params) {
    auto & registry = ElementRegistry::instance();

    // For RaggedAnalogTimeSeries → AnalogTimeSeries
    if constexpr (std::is_same_v<InContainer, RaggedAnalogTimeSeries> &&
                  std::is_same_v<OutContainer, AnalogTimeSeries>) {
        std::size_t const expected_times = input.getTimeCount();
        std::vector<TimeFrameIndex> time_indices;
        std::vector<OutElement> output_values;
        time_indices.reserve(expected_times);
        output_values.reserve(expected_times);

        std::vector<InElement> group_buffer;
        auto const flush_group = [&](TimeFrameIndex time) {
            auto result = registry.executeTimeGrouped<InElement, OutElement, Params>(
                    transform_name, std::span<InElement const>{group_buffer}, params);
            time_indices.push_back(time);
            output_values.push_back(result.empty() ? OutElement{} : result[0]);
            group_buffer.clear();
        };

        std::optional<TimeFrameIndex> current_time;
        for (auto const elem: input.elements()) {
            if (current_time.has_value() && elem.time() != *current_time) {
                flush_group(*current_time);
            }
            current_time = elem.time();
            group_buffer.push_back(elem.value());
        }
        if (current_time.has_value()) {
            flush_group(*current_time);
        }

        // Create output container directly from parallel vectors (avoids O(N log N) map + 64->32->64 narrowing)
        auto output = std::make_shared<AnalogTimeSeries>(std::move(output_values), std::move(time_indices));
        output->setTimeFrame(input.getTimeFrame());

        return output;
    } else {
        static_assert(std::is_same_v<InContainer, void>, "Unsupported container combination");
    }
}

/**
 * @brief Apply time-grouped transform (no params version)
 */
template<typename InContainer, typename OutContainer, typename InElement, typename OutElement>
    requires Neuralyzer::TypeTraits::RaggedContainer<InContainer> &&
             std::is_same_v<Neuralyzer::TypeTraits::ElementFor_t<InContainer>, InElement>
std::shared_ptr<OutContainer> applyTimeGroupedTransform(
        InContainer const & input,
        std::string const & transform_name) {
    return applyTimeGroupedTransform<InContainer, OutContainer, InElement, OutElement, NoParams>(
            input, transform_name, NoParams{});
}

// ============================================================================
// View-Based Transform Helpers (Lazy Evaluation)
// ============================================================================

/**
 * @brief Apply element transform to a container, returning a lazy view
 * 
 * This function returns a lazy range view that applies the transform on-demand
 * as elements are accessed. No materialization occurs until the view is consumed
 * (e.g., by constructing a container from it).
 * 
 * The returned view preserves the (TimeFrameIndex, TransformedData) structure,
 * making it suitable for further view-based transformations or final materialization.
 * 
 * @tparam InContainer Input container type (must have elements() view)
 * @tparam InElement Input element type
 * @tparam OutElement Output element type
 * @tparam Params Parameter type for the transform
 * 
 * @param input Input container
 * @param transform_name Name of registered transform
 * @param params Parameters for the transform
 * @return Lazy range view of (TimeFrameIndex, OutElement) pairs
 * 
 * @example
 * ```cpp
 * // No materialization happens here - just creates a view
 * auto view = applyElementTransformView<MaskData, Mask2D, float, MaskAreaParams>(
 *     mask_data, "CalculateMaskArea", params);
 * 
 * // Chain another transform on the view
 * auto chained_view = view | std::views::transform([](auto pair) { 
 *     return std::make_pair(pair.first, pair.second * 2.0f);
 * });
 * 
 * // Materialize only when needed
 * auto result = std::make_shared<RaggedAnalogTimeSeries>(chained_view);
 * ```
 */
template<typename InContainer, typename InElement, typename OutElement, typename Params>
    requires requires(InContainer const & c) { c.elements(); } &&
             std::is_same_v<Neuralyzer::TypeTraits::ElementFor_t<InContainer>, InElement>
auto applyElementTransformView(
        InContainer const & input,
        std::string const & transform_name,
        Params const & params) {
    auto & registry = ElementRegistry::instance();

    // Create a view that transforms each element lazily
    return input.elements() | std::views::transform([&registry, transform_name, params](auto const & elem) {
               // Extract the actual data element
               InElement const & data = extractElement<decltype(elem), InElement>(elem);

               // Transform it (this is the only computation that happens per element access)
               auto result = registry.execute<InElement, OutElement, Params>(
                       transform_name, data, params);

               auto const time = extractTime(elem);

               // Return (time, transformed_data) pair
               return std::make_pair(time, result);
           });
}

/**
 * @brief Apply element transform returning a lazy view (no params version)
 */
template<typename InContainer, typename InElement, typename OutElement>
    requires requires(InContainer const & c) { c.elements(); } &&
             std::is_same_v<Neuralyzer::TypeTraits::ElementFor_t<InContainer>, InElement>
auto applyElementTransformView(
        InContainer const & input,
        std::string const & transform_name) {
    return applyElementTransformView<InContainer, InElement, OutElement, NoParams>(
            input, transform_name, NoParams{});
}

// ============================================================================
// Simplified API using type deduction
// ============================================================================

/**
 * @brief Apply a registered transform by name, automatically deducing container types
 * 
 * This is a simplified API that uses the registry metadata to determine
 * the appropriate output container type.
 * 
 * @tparam InContainer Input container type
 * @tparam Params Parameter type
 * 
 * @param input Input container
 * @param transform_name Name of registered transform
 * @param params Parameters for the transform
 * @return Shared pointer to output container (type determined by registry)
 */
template<typename InContainer, typename Params>
auto applyTransform(
        InContainer const & input,
        std::string const & transform_name,
        Params const & params) {
    auto & registry = ElementRegistry::instance();
    auto const * meta = registry.getMetadata(transform_name);

    if (!meta) {
        throw std::runtime_error("Transform not found: " + transform_name);
    }

    using InElement = Neuralyzer::TypeTraits::ElementFor_t<InContainer>;

    // Verify input type matches
    if (meta->input_type != typeid(InElement)) {
        throw std::runtime_error("Input type mismatch for transform: " + transform_name);
    }

    // Determine output type and dispatch
    if (meta->output_type == typeid(float)) {
        if (meta->is_time_grouped) {
            // Time-grouped transform: likely reducing to single value per time
            return applyTimeGroupedTransform<InContainer, AnalogTimeSeries, InElement, float, Params>(
                    input, transform_name, params);
        } else {
            // Element transform: preserves ragged structure
            return applyElementTransform<InContainer, RaggedAnalogTimeSeries, InElement, float, Params>(
                    input, transform_name, params);
        }
    }

    throw std::runtime_error("Unsupported output type for transform: " + transform_name);
}

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_CONTAINER_TRANSFORM_HPP

/**
 * @file ContainerTransform.hpp
 * @brief Template helpers for lifting single registered element or time-grouped transforms onto containers and lazy views
 *
 * Provides direct compile-time typed wrappers (`applyElementTransform`, `applyTimeGroupedTransform`,
 * `applyElementTransformView`, `applyTransform`) that resolve a transform callable once in
 * `ElementRegistry` and lift it across a container's `.elements()` range without per-element
 * registry lookups or exceptions.
 *
 * @note Owns single-step typed lifting utilities; multi-step runtime pipeline execution lives in
 *       `TransformPipeline`.
 */
#ifndef NEURALYZER_V2_CONTAINER_TRANSFORM_HPP
#define NEURALYZER_V2_CONTAINER_TRANSFORM_HPP

#include "core/ElementRegistry.hpp"
#include "core/PipelineError.hpp"
#include "detail/ExtractElement.hpp"
#include "extension/ElementTransform.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"

#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

// ============================================================================
// Container Transform Helpers
// ============================================================================

/**
 * @brief Apply element transform to a ragged container, returning `nullptr` if unregistered.
 */
template<typename InContainer, typename OutContainer, typename InElement, typename OutElement, typename Params>
    requires Neuralyzer::TypeTraits::RaggedContainer<InContainer> &&
             std::is_same_v<Neuralyzer::TypeTraits::ElementFor_t<InContainer>, InElement>
std::shared_ptr<OutContainer> applyElementTransform(
        InContainer const & input,
        std::string const & transform_name,
        Params const & params) {
    auto & registry = ElementRegistry::instance();
    auto transform = registry.getTransform<InElement, OutElement, Params>(transform_name);
    if (!transform) {
        return nullptr;
    }

    // Stage transformed elements via zero-copy unbound builder
    auto builder = OutContainer::builder();
    builder.reserve(input.getTotalEntryCount());

    for (auto const & elem: input.elements()) {
        InElement const & data = extractElement<decltype(elem), InElement>(elem);
        OutElement result = transform->execute(data, params, ComputeContext{});
        builder.append(extractTime(elem), std::move(result));
    }

    return std::move(builder).build(input.getTimeFrame());
}

/**
 * @brief Apply element transform to a ragged container (no params version).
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
 * @brief Apply time-grouped transform to reduce ragged time series, returning `nullptr` if unregistered.
 */
template<typename InContainer, typename OutContainer, typename InElement, typename OutElement, typename Params>
    requires Neuralyzer::TypeTraits::RaggedContainer<InContainer> &&
             std::is_same_v<Neuralyzer::TypeTraits::ElementFor_t<InContainer>, InElement>
std::shared_ptr<OutContainer> applyTimeGroupedTransform(
        InContainer const & input,
        std::string const & transform_name,
        Params const & params) {
    auto & registry = ElementRegistry::instance();
    auto transform = registry.getTimeGroupedTransform<InElement, OutElement, Params>(transform_name);
    if (!transform) {
        return nullptr;
    }

    if constexpr (std::is_same_v<InContainer, RaggedAnalogTimeSeries> &&
                  std::is_same_v<OutContainer, AnalogTimeSeries>) {
        std::size_t const expected_times = input.getTimeCount();
        std::vector<TimeFrameIndex> time_indices;
        std::vector<OutElement> output_values;
        time_indices.reserve(expected_times);
        output_values.reserve(expected_times);

        std::vector<InElement> group_buffer;
        auto const flush_group = [&](TimeFrameIndex time) {
            auto result = transform->execute(std::span<InElement const>{group_buffer}, params);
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

        auto output = std::make_shared<AnalogTimeSeries>(std::move(output_values), std::move(time_indices));
        output->setTimeFrame(input.getTimeFrame());

        return output;
    } else {
        static_assert(std::is_same_v<InContainer, void>, "Unsupported container combination");
    }
}

/**
 * @brief Apply time-grouped transform (no params version).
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
 * @brief Apply element transform to a container, returning a lazy view or `PipelineError` if unregistered.
 */
template<typename InContainer, typename InElement, typename OutElement, typename Params>
    requires requires(InContainer const & c) { c.elements(); } &&
             std::is_same_v<Neuralyzer::TypeTraits::ElementFor_t<InContainer>, InElement>
[[nodiscard]] auto applyElementTransformView(
        InContainer const & input,
        std::string const & transform_name,
        Params const & params) {
    auto & registry = ElementRegistry::instance();
    auto transform = registry.getTransform<InElement, OutElement, Params>(transform_name);

    auto make_view = [&](auto bound_transform) {
        return input.elements() |
               std::views::transform([tf = std::move(bound_transform), params](auto const & elem) {
                   InElement const & data = extractElement<decltype(elem), InElement>(elem);
                   OutElement result = tf->execute(data, params, ComputeContext{});
                   auto const time = extractTime(elem);
                   return std::make_pair(time, std::move(result));
               });
    };

    using ViewType = decltype(make_view(transform));
    if (!transform) {
        return std::expected<ViewType, PipelineError>{std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnknownTransform,
                .operation_name = transform_name,
                .message = "Transform not found: " + transform_name})};
    }
    return std::expected<ViewType, PipelineError>{make_view(std::move(transform))};
}

/**
 * @brief Apply element transform returning a lazy view (no params version).
 */
template<typename InContainer, typename InElement, typename OutElement>
    requires requires(InContainer const & c) { c.elements(); } &&
             std::is_same_v<Neuralyzer::TypeTraits::ElementFor_t<InContainer>, InElement>
[[nodiscard]] auto applyElementTransformView(
        InContainer const & input,
        std::string const & transform_name) {
    return applyElementTransformView<InContainer, InElement, OutElement, NoParams>(
            input, transform_name, NoParams{});
}

// ============================================================================
// Simplified API using type deduction
// ============================================================================

/**
 * @brief Apply a registered transform by name, automatically deducing container types.
 */
template<typename InContainer, typename Params>
[[nodiscard]] std::expected<DataTypeVariant, PipelineError> applyTransform(
        InContainer const & input,
        std::string const & transform_name,
        Params const & params) {
    auto & registry = ElementRegistry::instance();
    auto const * meta = registry.getMetadata(transform_name);

    if (!meta) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnknownTransform,
                .operation_name = transform_name,
                .message = "Transform not found: " + transform_name});
    }

    using InElement = Neuralyzer::TypeTraits::ElementFor_t<InContainer>;

    if (meta->input_type != typeid(InElement)) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::InputTypeMismatch,
                .operation_name = transform_name,
                .message = "Input type mismatch for transform: " + transform_name});
    }

    if (meta->output_type == typeid(float)) {
        if (meta->is_time_grouped) {
            auto out = applyTimeGroupedTransform<InContainer, AnalogTimeSeries, InElement, float, Params>(
                    input, transform_name, params);
            if (!out) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::UnknownTransform,
                        .operation_name = transform_name,
                        .message = "Failed to execute time-grouped transform: " + transform_name});
            }
            return DataTypeVariant{std::move(out)};
        }
        auto out = applyElementTransform<InContainer, RaggedAnalogTimeSeries, InElement, float, Params>(
                input, transform_name, params);
        if (!out) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnknownTransform,
                    .operation_name = transform_name,
                    .message = "Failed to execute element transform: " + transform_name});
        }
        return DataTypeVariant{std::move(out)};
    }

    return std::unexpected(PipelineError{
            .code = PipelineErrorCode::OutputTypeMismatch,
            .operation_name = transform_name,
            .message = "Unsupported output type for transform: " + transform_name});
}

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_CONTAINER_TRANSFORM_HPP

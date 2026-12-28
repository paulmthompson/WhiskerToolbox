/**
 * @file TypeChainResolver.cpp
 * @brief Implementation of data-free type-chain resolution
 */

#include "TypeChainResolver.hpp"

#include "DataManager/utils/ContainerTypeIndex.hpp"
#include "ElementRegistry.hpp"
#include "RangeReductionRegistry.hpp"
#include "TransformPipeline.hpp"
#include "TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp"

#include <optional>
#include <ranges>

namespace Neuralyzer::Transforms::V2 {

using Neuralyzer::TypeTraits::TypeIndexMapper;

// ---------------------------------------------------------------------------
// Local helper — mirrors the dispatch in TransformPipeline::execute()
// ---------------------------------------------------------------------------

namespace {

/**
 * @brief Resolve the container type from an element type and ragged state
 *
 * For element types other than float the mapping is unambiguous.
 * For float, it depends on whether the chain is currently in a
 * ragged context (e.g., RaggedAnalogTimeSeries) or not.
 */
[[nodiscard]] std::optional<std::type_index> resolveContainerFromElement(
        std::type_index element_type,
        bool is_ragged) noexcept {
    if (element_type == typeid(float)) {
        return is_ragged
                       ? TypeIndexMapper::tryStringToContainer("RaggedAnalogTimeSeries")
                       : TypeIndexMapper::tryStringToContainer("AnalogTimeSeries");
    }
    return TypeIndexMapper::tryElementToContainer(element_type);
}

/**
 * @brief Map an individual input type (element or container) to a container type.
 */
[[nodiscard]] std::type_index individualInputToContainerType(
        std::type_index individual_type) noexcept {
    return TypeIndexMapper::tryElementToContainer(individual_type).value_or(individual_type);
}

/**
 * @brief Check whether @p container matches any slot of a multi-input transform.
 */
[[nodiscard]] bool containerMatchesMultiInput(
        std::type_index container,
        std::vector<std::type_index> const & individual_input_types) {
    return std::ranges::any_of(individual_input_types, [&](std::type_index const & input_type) {
        return individualInputToContainerType(input_type) == container;
    });
}

/**
 * @brief Resolve output container for a multi-input element transform.
 */
[[nodiscard]] std::optional<std::type_index> resolveMultiInputElementOutput(
        TransformMetadata const & meta,
        bool is_ragged) noexcept {
    return resolveContainerFromElement(meta.output_type, is_ragged);
}

/**
 * @brief Resolve output container for a multi-input container transform.
 */
[[nodiscard]] std::type_index resolveMultiInputContainerOutput(
        ContainerTransformMetadata const & meta) noexcept {
    return meta.output_container_type;
}

}// anonymous namespace

// ---------------------------------------------------------------------------
// resolveTypeChain
// ---------------------------------------------------------------------------

TypeChainResult resolveTypeChain(
        std::type_index input_container_type,
        std::span<std::string const> step_names) {

    TypeChainResult result;
    auto & registry = ElementRegistry::instance();

    auto current_container = input_container_type;
    std::type_index current_element =
            TypeIndexMapper::tryContainerToElement(current_container).value_or(typeid(void));
    bool is_ragged = TypeIndexMapper::isContainerRagged(current_container);

    // --- Walk the chain ------------------------------------------------------
    for (auto const & name: step_names) {
        StepTypeInfo info;
        info.input_type_name = TypeIndexMapper::containerToString(current_container);

        // ---- Container-level transform? ------------------------------------
        auto const * cmeta = registry.getContainerMetadata(name);
        if (cmeta != nullptr) {
            if (cmeta->is_multi_input && cmeta->individual_input_types.size() >= 2) {
                info.is_valid = containerMatchesMultiInput(current_container, cmeta->individual_input_types);
                auto const output_container = resolveMultiInputContainerOutput(*cmeta);
                std::string const mapped_name = TypeIndexMapper::containerToString(output_container);
                info.output_type_name = (mapped_name == "Unknown" && !cmeta->output_type_name.empty())
                                                ? cmeta->output_type_name
                                                : mapped_name;

                if (info.is_valid) {
                    current_container = output_container;
                    if (auto const elem = TypeIndexMapper::tryContainerToElement(current_container)) {
                        current_element = *elem;
                    }
                    is_ragged = TypeIndexMapper::isContainerRagged(current_container);
                }
            } else {
                info.is_valid = (cmeta->input_container_type == current_container);

                auto const output_container = cmeta->output_container_type;
                info.output_type_name = TypeIndexMapper::containerToString(output_container);

                if (info.is_valid) {
                    current_container = output_container;
                    if (auto const elem = TypeIndexMapper::tryContainerToElement(current_container)) {
                        current_element = *elem;
                    }
                    is_ragged = TypeIndexMapper::isContainerRagged(current_container);
                }
            }

        } else {
            // ---- Element-level transform ------------------------------------
            auto const * meta = registry.getMetadata(name);
            if (meta == nullptr) {
                info.is_valid = false;
                info.output_type_name = "Unknown";
                result.steps.push_back(info);
                result.all_valid = false;
                continue;
            }

            if (meta->is_multi_input && meta->individual_input_types.size() >= 2) {
                info.is_valid = containerMatchesMultiInput(current_container, meta->individual_input_types);

                if (info.is_valid) {
                    current_element = meta->output_type;
                    if (auto const resolved = resolveMultiInputElementOutput(*meta, is_ragged)) {
                        current_container = *resolved;
                    }
                    info.output_type_name = TypeIndexMapper::containerToString(current_container);
                } else if (auto const hypothetical = resolveMultiInputElementOutput(*meta, is_ragged)) {
                    info.output_type_name = TypeIndexMapper::containerToString(*hypothetical);
                } else {
                    info.output_type_name = meta->output_type_name;
                }
            } else {
                info.is_valid = (meta->input_type == current_element);

                if (info.is_valid) {
                    current_element = meta->output_type;

                    // Mirror TransformPipeline::execute() ragged tracking
                    if (meta->is_time_grouped) {
                        is_ragged = !meta->produces_single_output;
                    }

                    if (auto const resolved = resolveContainerFromElement(current_element, is_ragged)) {
                        current_container = *resolved;
                    }
                    info.output_type_name = TypeIndexMapper::containerToString(current_container);
                } else if (auto const hypothetical = resolveContainerFromElement(meta->output_type, is_ragged)) {
                    info.output_type_name = TypeIndexMapper::containerToString(*hypothetical);
                } else {
                    info.output_type_name = "Unknown";
                }
            }
        }

        if (!info.is_valid) {
            result.all_valid = false;
        }
        result.steps.push_back(info);
    }

    result.output_element_type = current_element;
    result.output_container_type = current_container;
    return result;
}

TypeChainResult resolvePipelineTypeChain(
        std::type_index input_container_type,
        TransformPipeline const & pipeline) {
    auto const step_names = pipeline.getStepNames();
    return resolveTypeChain(input_container_type, std::span<std::string const>{step_names});
}

bool pipelineProducesFloat(
        std::type_index input_container_type,
        TransformPipeline const & pipeline) {
    std::type_index post_steps_container = input_container_type;
    std::optional<std::type_index> post_steps_element =
            TypeIndexMapper::tryContainerToElement(input_container_type);

    if (!pipeline.empty()) {
        auto const chain = resolvePipelineTypeChain(input_container_type, pipeline);
        if (!chain.all_valid) {
            return false;
        }
        post_steps_container = chain.output_container_type;
        post_steps_element = chain.output_element_type;
    }

    if (auto const & range_reduction = pipeline.getRangeReduction();
        range_reduction.has_value()) {
        if (!Neuralyzer::Gather::isFloatCompatibleReductionOutput(range_reduction->output_type)) {
            return false;
        }
        auto const red_in =
                Neuralyzer::Gather::reductionElementTypeForContainer(post_steps_container);
        return red_in.has_value() &&
               RangeReductionRegistry::instance().hasReductionForInputType(
                       range_reduction->reduction_name, *red_in);
    }

    return post_steps_element.has_value() && *post_steps_element == typeid(float);
}

}// namespace Neuralyzer::Transforms::V2

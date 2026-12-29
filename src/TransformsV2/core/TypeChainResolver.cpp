/**
 * @file TypeChainResolver.cpp
 * @brief Implementation of data-free container and row-anchored type-chain resolution
 */

#include "TypeChainResolver.hpp"

#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "DataManager/utils/ContainerTypeIndex.hpp"
#include "ElementRegistry.hpp"
#include "RangeReductionRegistry.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformPipeline.hpp"
#include "TransformsV2/algorithms/FilterInInterval/FilterInInterval.hpp"
#include "TransformsV2/algorithms/SampleAtTick/SampleAtTick.hpp"
#include "TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp"

#include <any>
#include <optional>
#include <ranges>

namespace Neuralyzer::Transforms::V2 {

using Neuralyzer::TypeTraits::TypeIndexMapper;

// ---------------------------------------------------------------------------
// Local helpers — mirror the dispatch in TransformPipeline::execute()
// ---------------------------------------------------------------------------

namespace {

/**
 * @brief Resolve the container type from an element type and ragged state.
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

[[nodiscard]] std::string describeValueOrContainerType(std::type_index t) {
    if (t == typeid(float)) {
        return "float";
    }
    if (t == typeid(ClockTicks)) {
        return "ClockTicks";
    }
    if (t == typeid(ClockTicksInterval)) {
        return "ClockTicksInterval";
    }
    if (t == typeid(TimeFrameIndex)) {
        return "TimeFrameIndex";
    }
    if (t == typeid(EntityId)) {
        return "EntityId";
    }
    if (t == typeid(Mask2D)) {
        return "Mask2D";
    }
    if (t == typeid(Line2D)) {
        return "Line2D";
    }
    if (t == typeid(Point2D<float>)) {
        return "Point2D<float>";
    }
    return TypeIndexMapper::containerToString(t);
}

[[nodiscard]] bool canAcceptEntityIdAtStep0(RowInputDescriptor const & row_input) noexcept {
    if (!row_input.entity_kind.has_value()) {
        return false;
    }
    EntityKind const kind = *row_input.entity_kind;
    return kind != EntityKind::ContainerEntity && kind != EntityKind::TimeFrameEntity;
}

[[nodiscard]] StepTypeInfo advanceContainerModeStep(
        std::string const & name,
        std::type_index & current_container,
        std::type_index & current_element,
        bool & is_ragged,
        ElementRegistry const & registry) {
    StepTypeInfo info;
    info.input_type_name = TypeIndexMapper::containerToString(current_container);

    // Payload-bound row-window gather steps cannot nest inside an already-gathered container stream
    if (name == "FilterInInterval") {
        info.is_valid = false;
        info.output_type_name = "Unknown";
        return info;
    }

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
                current_element = TypeIndexMapper::tryContainerToElement(current_container)
                                          .value_or(std::type_index(typeid(void)));
                is_ragged = TypeIndexMapper::isContainerRagged(current_container);
            }
        } else {
            info.is_valid = (cmeta->input_container_type == current_container);
            auto const output_container = cmeta->output_container_type;
            info.output_type_name = TypeIndexMapper::containerToString(output_container);

            if (info.is_valid) {
                current_container = output_container;
                current_element = TypeIndexMapper::tryContainerToElement(current_container)
                                          .value_or(std::type_index(typeid(void)));
                is_ragged = TypeIndexMapper::isContainerRagged(current_container);
            }
        }
        return info;
    }

    auto const * meta = registry.getMetadata(name);
    if (meta == nullptr) {
        info.is_valid = false;
        info.output_type_name = "Unknown";
        return info;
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

    return info;
}

}// anonymous namespace

// ---------------------------------------------------------------------------
// Public resolvers
// ---------------------------------------------------------------------------

std::type_index individualInputToContainerType(
        std::type_index individual_type) noexcept {
    return TypeIndexMapper::tryElementToContainer(individual_type).value_or(individual_type);
}

std::optional<RowInputDescriptor> rowInputDescriptorForContainer(
        std::type_index container_type) noexcept {
    if (auto const mask_t = TypeIndexMapper::tryStringToContainer("MaskData");
        mask_t.has_value() && container_type == *mask_t) {
        return RowInputDescriptor{
                .entity_kind = EntityKind::MaskEntity,
                .dereferenced_value_type = typeid(Mask2D)};
    }
    if (auto const line_t = TypeIndexMapper::tryStringToContainer("LineData");
        line_t.has_value() && container_type == *line_t) {
        return RowInputDescriptor{
                .entity_kind = EntityKind::LineEntity,
                .dereferenced_value_type = typeid(Line2D)};
    }
    if (auto const point_t = TypeIndexMapper::tryStringToContainer("PointData");
        point_t.has_value() && container_type == *point_t) {
        return RowInputDescriptor{
                .entity_kind = EntityKind::PointEntity,
                .dereferenced_value_type = typeid(Point2D<float>)};
    }
    if (auto const event_t = TypeIndexMapper::tryStringToContainer("DigitalEventSeries");
        event_t.has_value() && container_type == *event_t) {
        return RowInputDescriptor{
                .entity_kind = EntityKind::EventEntity,
                .dereferenced_value_type = typeid(ClockTicks)};
    }
    if (auto const interval_t = TypeIndexMapper::tryStringToContainer("DigitalIntervalSeries");
        interval_t.has_value() && container_type == *interval_t) {
        return RowInputDescriptor{
                .entity_kind = EntityKind::IntervalEntity,
                .dereferenced_value_type = typeid(ClockTicksInterval)};
    }
    return std::nullopt;
}

TypeChainResult resolveTypeChain(
        std::type_index input_container_type,
        std::span<std::string const> step_names) {
    TypeChainResult result;
    auto const & registry = ElementRegistry::instance();

    auto current_container = input_container_type;
    std::type_index current_element =
            TypeIndexMapper::tryContainerToElement(current_container).value_or(typeid(void));
    bool is_ragged = TypeIndexMapper::isContainerRagged(current_container);

    for (auto const & name: step_names) {
        StepTypeInfo info = advanceContainerModeStep(
                name, current_container, current_element, is_ragged, registry);
        if (!info.is_valid) {
            result.all_valid = false;
        }
        result.steps.push_back(std::move(info));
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

TypeChainResult resolveRowPipelineTypeChain(
        RowInputDescriptor const & row_input,
        TransformPipeline const & pipeline,
        ExternalSourceTypeLookupFn const & resolve_external_source) {
    TypeChainResult result;
    auto const & registry = ElementRegistry::instance();

    bool in_container_mode =
            row_input.entity_kind.has_value() &&
            (*row_input.entity_kind == EntityKind::ContainerEntity);

    std::type_index current_container =
            in_container_mode ? row_input.dereferenced_value_type : std::type_index(typeid(void));
    std::type_index current_element =
            in_container_mode
                    ? TypeIndexMapper::tryContainerToElement(current_container)
                              .value_or(std::type_index(typeid(void)))
                    : row_input.dereferenced_value_type;
    bool is_ragged = in_container_mode && TypeIndexMapper::isContainerRagged(current_container);

    if (in_container_mode && TypeIndexMapper::containerToString(current_container) == "Unknown") {
        result.all_valid = false;
        return result;
    }

    for (std::size_t idx = 0U; idx < pipeline.size(); ++idx) {
        auto const & step = pipeline.getStep(idx);
        std::string const & name = step.transform_name;

        if (in_container_mode) {
            StepTypeInfo info = advanceContainerModeStep(
                    name, current_container, current_element, is_ragged, registry);
            if (!info.is_valid) {
                result.all_valid = false;
            }
            result.steps.push_back(std::move(info));
            continue;
        }

        StepTypeInfo info;
        info.input_type_name = describeValueOrContainerType(current_element);

        // 1. Payload-bound gather transition: ClockTicksInterval -> concrete viewable container
        if (name == "FilterInInterval") {
            auto const * fp = std::any_cast<FilterInIntervalParams>(&step.params);
            bool const has_source =
                    fp != nullptr && (!fp->source_key.empty() || fp->resolved_source_id != 0U);
            std::optional<std::type_index> target_container;
            if (has_source && resolve_external_source) {
                target_container = resolve_external_source(
                        fp->source_key, EntityId{fp->resolved_source_id});
            }
            bool const valid_gather =
                    (current_element == std::type_index(typeid(ClockTicksInterval))) &&
                    target_container.has_value() &&
                    Neuralyzer::Gather::supportsIntervalGather(*target_container);

            info.is_valid = valid_gather;
            if (valid_gather) {
                in_container_mode = true;
                current_container = *target_container;
                current_element = TypeIndexMapper::tryContainerToElement(current_container)
                                          .value_or(std::type_index(typeid(void)));
                is_ragged = TypeIndexMapper::isContainerRagged(current_container);
                info.output_type_name = TypeIndexMapper::containerToString(current_container);
            } else {
                info.output_type_name = target_container.has_value()
                                                ? TypeIndexMapper::containerToString(*target_container)
                                                : "Unknown";
                result.all_valid = false;
            }
            result.steps.push_back(std::move(info));
            continue;
        }

        // 2. Payload-bound instant sample: ClockTicks -> float (requires AnalogTimeSeries target)
        if (name == "SampleAtTick") {
            auto const * sp = std::any_cast<SampleAtTickParams>(&step.params);
            bool const has_source =
                    sp != nullptr && (!sp->source_key.empty() || sp->resolved_source_id != 0U);
            bool valid_target = has_source;
            if (has_source && resolve_external_source) {
                auto const target_opt = resolve_external_source(
                        sp->source_key, EntityId{sp->resolved_source_id});
                auto const analog_type = TypeIndexMapper::tryStringToContainer("AnalogTimeSeries");
                valid_target = target_opt.has_value() && analog_type.has_value() &&
                               (*target_opt == *analog_type);
            }
            info.is_valid = (current_element == std::type_index(typeid(ClockTicks))) && valid_target;
            info.output_type_name = "float";
            if (info.is_valid) {
                current_element = std::type_index(typeid(float));
            } else {
                result.all_valid = false;
            }
            result.steps.push_back(std::move(info));
            continue;
        }

        // 3. Pure 1-to-1 row element transform (including Step-0 EntityId -> ... on temporal entities)
        if (registry.getContainerMetadata(name) != nullptr) {
            info.is_valid = false;
            info.output_type_name = "Unknown";
            result.all_valid = false;
            result.steps.push_back(std::move(info));
            continue;
        }

        auto const * meta = registry.getMetadata(name);
        if (meta == nullptr || meta->is_time_grouped || meta->is_multi_input) {
            info.is_valid = false;
            info.output_type_name = (meta != nullptr && !meta->output_type_name.empty())
                                            ? meta->output_type_name
                                            : "Unknown";
            result.all_valid = false;
            result.steps.push_back(std::move(info));
            continue;
        }

        bool const matches_entity_step0 =
                (idx == 0U) &&
                (meta->input_type == std::type_index(typeid(EntityId))) &&
                canAcceptEntityIdAtStep0(row_input);
        if (matches_entity_step0) {
            info.input_type_name = "EntityId";
            info.is_valid = true;
        } else {
            info.is_valid = (meta->input_type == current_element);
        }

        info.output_type_name = describeValueOrContainerType(meta->output_type);
        if (info.is_valid) {
            current_element = meta->output_type;
        } else {
            result.all_valid = false;
        }
        result.steps.push_back(std::move(info));
    }

    result.output_element_type = current_element;
    result.output_container_type = current_container;
    return result;
}

bool rowPipelineProducesColumnBlock(
        RowInputDescriptor const & row_input,
        TransformPipeline const & pipeline,
        ExternalSourceTypeLookupFn const & resolve_external_source) {
    auto const chain = resolveRowPipelineTypeChain(row_input, pipeline, resolve_external_source);
    if (!chain.all_valid) {
        return false;
    }

    bool const in_container_mode = (chain.output_container_type != std::type_index(typeid(void)));
    if (!in_container_mode) {
        if (pipeline.hasRangeReduction()) {
            return false;
        }
        return chain.output_element_type == std::type_index(typeid(float));
    }

    if (auto const & range_reduction = pipeline.getRangeReduction(); range_reduction.has_value()) {
        if (!Neuralyzer::Gather::isFloatCompatibleReductionOutput(range_reduction->output_type)) {
            return false;
        }
        auto const red_in =
                Neuralyzer::Gather::reductionElementTypeForContainer(chain.output_container_type);
        return red_in.has_value() &&
               RangeReductionRegistry::instance().hasReductionForInputType(
                       range_reduction->reduction_name, *red_in);
    }

    auto const tensor_type = TypeIndexMapper::tryStringToContainer("TensorData");
    return tensor_type.has_value() && (chain.output_container_type == *tensor_type);
}

}// namespace Neuralyzer::Transforms::V2

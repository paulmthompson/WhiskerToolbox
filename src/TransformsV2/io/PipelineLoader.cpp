#include "PipelineLoader.hpp"

#include "core/ElementRegistry.hpp"
#include "core/RangeReductionRegistry.hpp"
#include "io/ParameterIO.hpp"

#include <rfl/json.hpp>

#include <filesystem>
#include <system_error>

namespace Neuralyzer::Transforms::V2::Examples {

std::expected<PipelineStep, PipelineError> createPipelineStepFromRegistry(
        ElementRegistry const & registry,
        std::string const & transform_name,
        std::any const & params_any) {
    // Check both element and container transform registries
    std::type_index params_type = typeid(void);

    auto const * element_meta = registry.getMetadata(transform_name);
    if (element_meta != nullptr) {
        params_type = element_meta->params_type;
    } else {
        auto const * container_meta = registry.getContainerMetadata(transform_name);
        if (container_meta != nullptr) {
            params_type = container_meta->params_type;
        } else {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnknownTransform,
                    .operation_name = transform_name,
                    .message = "Transform '" + transform_name + "' not found"});
        }
    }

    auto & factory_registry = getPipelineStepFactoryRegistry();
    auto it = factory_registry.find(params_type);

    if (it == factory_registry.end()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ParameterParseError,
                .operation_name = transform_name,
                .message = "No PipelineStep factory registered for parameter type: " +
                           std::string(params_type.name())});
    }

    return it->second(transform_name, params_any);
}

rfl::Result<PipelineStep> loadStepFromDescriptor(PipelineStepDescriptor const & descriptor) {
    auto & registry = ElementRegistry::instance();

    // Validate transform exists (check both element and container registries)
    auto const * element_metadata = registry.getMetadata(descriptor.transform_name);
    auto const * container_metadata = registry.getContainerMetadata(descriptor.transform_name);
    if (!element_metadata && !container_metadata) {
        return rfl::error("Transform '" + descriptor.transform_name + "' not found in registry");
    }

    // Check if step is disabled
    if (descriptor.enabled.has_value() && !descriptor.enabled.value()) {
        return rfl::error("Step '" + descriptor.step_id + "' is disabled");
    }

    // Load parameters if provided, otherwise use default-constructed params
    PipelineStep step{descriptor.transform_name};
    if (descriptor.parameters.has_value()) {
        auto json_str = rfl::json::write(descriptor.parameters.value());

        auto params_res = loadParametersForTransformWithResult(descriptor.transform_name, json_str);
        if (!params_res) {
            return rfl::error("Failed to load parameters for transform '" +
                              descriptor.transform_name + "' in step '" +
                              descriptor.step_id + "': " +
                              std::string(params_res.error().what()));
        }

        auto step_res = createPipelineStepFromRegistry(registry, descriptor.transform_name, params_res.value());
        if (!step_res.has_value()) {
            return rfl::error("Failed to create pipeline step for transform '" +
                              descriptor.transform_name + "': " + step_res.error().message);
        }
        step = std::move(*step_res);
    } else {
        auto params_any = loadParametersForTransform(descriptor.transform_name, "{}");
        if (params_any.has_value()) {
            auto step_res = createPipelineStepFromRegistry(registry, descriptor.transform_name, params_any);
            if (!step_res.has_value()) {
                return rfl::error("Failed to create pipeline step with default params for transform '" +
                                  descriptor.transform_name + "': " + step_res.error().message);
            }
            step = std::move(*step_res);
        }
    }

    // Apply param_bindings if provided
    if (descriptor.param_bindings.has_value()) {
        for (auto const & [param_name, store_key]: descriptor.param_bindings.value()) {
            step.param_bindings[param_name] = store_key;
        }
    }

    return rfl::Result<PipelineStep>(std::move(step));
}

rfl::Result<ReductionStep> loadPreReductionFromDescriptor(
        PreReductionStepDescriptor const & descriptor) {
    auto & registry = RangeReductionRegistry::instance();

    auto const * metadata = registry.getMetadata(descriptor.reduction_name);
    if (!metadata) {
        return rfl::error("Range reduction '" + descriptor.reduction_name + "' not found in registry");
    }

    ReductionStep reduction;
    reduction.reduction_name = descriptor.reduction_name;
    reduction.output_key = descriptor.output_key;

    reduction.input_type = metadata->input_type;
    reduction.output_type = metadata->output_type;
    reduction.params_type = metadata->params_type;

    std::string const json_str = descriptor.parameters.has_value()
                                         ? rfl::json::write(descriptor.parameters.value())
                                         : std::string{"{}"};
    if (descriptor.parameters.has_value() ||
        metadata->params_type != std::type_index(typeid(NoReductionParams))) {
        auto params_res = registry.deserializeParametersWithError(descriptor.reduction_name, json_str);
        if (!params_res.has_value()) {
            return rfl::error("Failed to load parameters for reduction '" +
                              descriptor.reduction_name + "': " + params_res.error);
        }
        reduction.params = std::move(params_res.value);
    } else {
        reduction.params = std::any{NoReductionParams{}};
    }

    if (descriptor.param_bindings.has_value()) {
        for (auto const & [param_name, store_key]: descriptor.param_bindings.value()) {
            reduction.param_bindings[param_name] = store_key;
        }
    }

    return rfl::Result<ReductionStep>(std::move(reduction));
}

rfl::Result<std::pair<std::string, std::any>> loadRangeReductionFromDescriptor(
        RangeReductionStepDescriptor const & descriptor) {
    auto & registry = RangeReductionRegistry::instance();

    auto const * metadata = registry.getMetadata(descriptor.reduction_name);
    if (!metadata) {
        return rfl::error("Range reduction '" + descriptor.reduction_name + "' not found in registry");
    }

    std::string const json_str = descriptor.parameters.has_value()
                                         ? rfl::json::write(descriptor.parameters.value())
                                         : std::string{"{}"};
    if (descriptor.parameters.has_value() ||
        metadata->params_type != std::type_index(typeid(NoReductionParams))) {
        auto params_res = registry.deserializeParametersWithError(descriptor.reduction_name, json_str);
        if (!params_res.has_value()) {
            return rfl::error("Failed to load parameters for reduction '" +
                              descriptor.reduction_name + "': " + params_res.error);
        }

        return rfl::Result<std::pair<std::string, std::any>>(
                std::make_pair(descriptor.reduction_name, std::move(params_res.value)));
    }
    return rfl::Result<std::pair<std::string, std::any>>(
            std::make_pair(descriptor.reduction_name, std::any{NoReductionParams{}}));
}

rfl::Result<TransformPipeline> loadPipelineFromDescriptor(
        PipelineDescriptor const & descriptor,
        bool allow_empty) {
    if (!allow_empty && descriptor.steps.empty() && !descriptor.range_reduction.has_value()) {
        return rfl::error("Pipeline must have at least one step or a range reduction");
    }

    TransformPipeline pipeline;

    if (descriptor.pre_reductions.has_value()) {
        for (size_t i = 0; i < descriptor.pre_reductions.value().size(); ++i) {
            auto const & reduction_desc = descriptor.pre_reductions.value()[i];

            auto reduction_result = loadPreReductionFromDescriptor(reduction_desc);
            if (!reduction_result) {
                return rfl::error("Failed to load pre-reduction " + std::to_string(i) +
                                  " ('" + reduction_desc.reduction_name + "'): " +
                                  std::string(reduction_result.error().what()));
            }

            pipeline.addPreReduction(std::move(reduction_result.value()));
        }
    }

    for (size_t i = 0; i < descriptor.steps.size(); ++i) {
        auto const & step_desc = descriptor.steps[i];

        auto step_result = loadStepFromDescriptor(step_desc);
        if (!step_result) {
            return rfl::error("Failed to load step " + std::to_string(i) +
                              " ('" + step_desc.step_id + "'): " +
                              std::string(step_result.error().what()));
        }

        pipeline.addStep(step_result.value());
    }

    if (descriptor.range_reduction.has_value()) {
        auto reduction_result = loadRangeReductionFromDescriptor(descriptor.range_reduction.value());
        if (!reduction_result) {
            return rfl::error("Failed to load range reduction: " +
                              std::string(reduction_result.error().what()));
        }

        auto const & [name, params] = reduction_result.value();
        pipeline.setRangeReductionErased(name, params);
    }

    return rfl::Result<TransformPipeline>(std::move(pipeline));
}

rfl::Result<TransformPipeline> loadPipelineFromJson(std::string const & json_str) {
    auto descriptor_result = rfl::json::read<PipelineDescriptor>(json_str);
    if (!descriptor_result) {
        return rfl::error("Failed to parse pipeline JSON: " +
                          std::string(descriptor_result.error().what()));
    }

    return loadPipelineFromDescriptor(descriptor_result.value(), /*allow_empty=*/false);
}

rfl::Result<TransformPipeline> loadPipelineFromFile(std::string const & filepath) {
    std::error_code ec;
    if (std::filesystem::is_directory(filepath, ec)) {
        return rfl::error("Failed to open file (path is a directory): " + filepath);
    }

    std::ifstream file(filepath);
    if (!file.is_open()) {
        return rfl::error("Failed to open file: " + filepath);
    }

    std::string const json_str((std::istreambuf_iterator<char>(file)),
                               std::istreambuf_iterator<char>());
    if (file.bad()) {
        return rfl::error("Failed while reading file: " + filepath);
    }

    return loadPipelineFromJson(json_str);
}

std::string savePipelineToJson(PipelineDescriptor const & descriptor) {
    return rfl::json::write(descriptor);
}

rfl::Result<rfl::Nothing> savePipelineToFile(std::string const & filepath,
                                             PipelineDescriptor const & descriptor) {
    std::ofstream file(filepath);
    if (!file.is_open()) {
        return rfl::error("Failed to open file for writing: " + filepath);
    }

    file << savePipelineToJson(descriptor);
    if (!file.good()) {
        return rfl::error("Failed to write pipeline file: " + filepath);
    }

    return rfl::Result<rfl::Nothing>(rfl::Nothing{});
}

rfl::Result<PipelineDescriptor> loadPipelineDescriptorFromJsonFile(std::string const & filepath) {
    std::error_code ec;
    if (std::filesystem::is_directory(filepath, ec)) {
        return rfl::error("Failed to open file (path is a directory): " + filepath);
    }

    std::ifstream file(filepath);
    if (!file.is_open()) {
        return rfl::error("Failed to open file: " + filepath);
    }

    std::string const json_str((std::istreambuf_iterator<char>(file)),
                               std::istreambuf_iterator<char>());
    if (file.bad()) {
        return rfl::error("Failed while reading file: " + filepath);
    }

    auto const descriptor_result = rfl::json::read<PipelineDescriptor>(json_str);
    if (!descriptor_result) {
        return rfl::error("Failed to parse pipeline JSON: " +
                          std::string(descriptor_result.error().what()));
    }

    return rfl::Result<PipelineDescriptor>(descriptor_result.value());
}

}// namespace Neuralyzer::Transforms::V2::Examples

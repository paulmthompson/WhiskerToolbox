/**
 * @file PipelineDescriptorBuilder.cpp
 * @brief Implementation of `TransformPipeline` -> `PipelineDescriptor` export and step DTO builders
 */
#include "TransformsV2/extension/PipelineDescriptorBuilder.hpp"

#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/RangeReductionRegistry.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"

#include <rfl/json.hpp>

#include <cstddef>
#include <utility>

namespace Neuralyzer::Transforms::V2 {

namespace {

[[nodiscard]] std::expected<std::optional<rfl::Generic>, PipelineError>
parseOptionalGenericJson(
        std::string_view const params_json,
        std::string const & op_name) {
    if (params_json.empty() || params_json == "{}") {
        return std::optional<rfl::Generic>{std::nullopt};
    }
    auto parsed = rfl::json::read<rfl::Generic>(std::string{params_json});
    if (!parsed) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ParameterParseError,
                .operation_name = op_name,
                .message = parsed.error().what()});
    }
    return std::optional<rfl::Generic>{std::move(parsed.value())};
}

}// namespace

std::expected<Examples::PipelineDescriptor, PipelineError>
exportPipelineToDescriptor(TransformPipeline const & pipeline) {
    auto const & elem_reg = ElementRegistry::instance();
    auto const & red_reg = RangeReductionRegistry::instance();

    Examples::PipelineDescriptor out;

    if (pipeline.hasPreReductions()) {
        std::vector<Examples::PreReductionStepDescriptor> pre_out;
        auto const & pre_steps = pipeline.getPreReductions();
        pre_out.reserve(pre_steps.size());
        for (auto const & pre: pre_steps) {
            if (!red_reg.hasReduction(pre.reduction_name)) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::UnknownRangeReduction,
                        .operation_name = pre.reduction_name,
                        .message = "Unknown pre-reduction '" + pre.reduction_name + "'"});
            }
            std::string const json_str = red_reg.serializeParameters(pre.reduction_name, pre.params);
            auto generic_opt = parseOptionalGenericJson(json_str, pre.reduction_name);
            if (!generic_opt.has_value()) {
                return std::unexpected(std::move(generic_opt.error()));
            }
            Examples::PreReductionStepDescriptor desc{
                    .reduction_name = pre.reduction_name,
                    .output_key = pre.output_key,
                    .parameters = std::move(*generic_opt)};
            if (!pre.param_bindings.empty()) {
                desc.param_bindings = pre.param_bindings;
            }
            pre_out.push_back(std::move(desc));
        }
        out.pre_reductions = std::move(pre_out);
    }

    out.steps.reserve(pipeline.size());
    for (std::size_t i = 0U; i < pipeline.size(); ++i) {
        auto const & step = pipeline.getStep(i);
        if (!elem_reg.hasTransform(step.transform_name)) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnknownTransform,
                    .operation_name = step.transform_name,
                    .message = "Unknown transform '" + step.transform_name + "'"});
        }
        std::string const json_str = elem_reg.serializeParameters(step.transform_name, step.params);
        auto generic_opt = parseOptionalGenericJson(json_str, step.transform_name);
        if (!generic_opt.has_value()) {
            return std::unexpected(std::move(generic_opt.error()));
        }
        Examples::PipelineStepDescriptor desc{
                .step_id = "step_" + std::to_string(i),
                .transform_name = step.transform_name,
                .parameters = std::move(*generic_opt)};
        if (!step.param_bindings.empty()) {
            desc.param_bindings = step.param_bindings;
        }
        out.steps.push_back(std::move(desc));
    }

    if (auto const & rr = pipeline.getRangeReduction(); rr.has_value()) {
        if (!red_reg.hasReduction(rr->reduction_name)) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnknownRangeReduction,
                    .operation_name = rr->reduction_name,
                    .message = "Unknown range reduction '" + rr->reduction_name + "'"});
        }
        std::string const json_str = red_reg.serializeParameters(rr->reduction_name, rr->params);
        auto generic_opt = parseOptionalGenericJson(json_str, rr->reduction_name);
        if (!generic_opt.has_value()) {
            return std::unexpected(std::move(generic_opt.error()));
        }
        out.range_reduction = Examples::RangeReductionStepDescriptor{
                .reduction_name = rr->reduction_name,
                .parameters = std::move(*generic_opt)};
    }

    return out;
}

std::optional<Examples::PipelineStepDescriptor>
makePipelineStepDescriptor(
        std::string transform_name,
        std::string_view const params_json,
        std::string step_id) {
    if (transform_name.empty()) {
        return std::nullopt;
    }
    auto generic_opt = parseOptionalGenericJson(params_json, transform_name);
    if (!generic_opt.has_value()) {
        return std::nullopt;
    }
    if (step_id.empty()) {
        step_id = "s_" + transform_name;
    }
    return Examples::PipelineStepDescriptor{
            .step_id = std::move(step_id),
            .transform_name = std::move(transform_name),
            .parameters = std::move(*generic_opt)};
}

std::optional<Examples::RangeReductionStepDescriptor>
makeRangeReductionDescriptor(
        std::string reduction_name,
        std::string_view const params_json) {
    if (reduction_name.empty()) {
        return std::nullopt;
    }
    auto generic_opt = parseOptionalGenericJson(params_json, reduction_name);
    if (!generic_opt.has_value()) {
        return std::nullopt;
    }
    return Examples::RangeReductionStepDescriptor{
            .reduction_name = std::move(reduction_name),
            .parameters = std::move(*generic_opt)};
}

}// namespace Neuralyzer::Transforms::V2

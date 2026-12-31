/**
 * @file RangeReductionRegistryRegistration.hpp
 * @brief Out-of-line registration templates for RangeReductionRegistry
 *
 * Include this header only in translation units that register range reductions
 * with RangeReductionRegistry. Callers that only query or execute reductions
 * should include RangeReductionRegistry.hpp instead to avoid pulling in
 * reflect-cpp JSON templates.
 */
#ifndef NEURALYZER_V2_RANGE_REDUCTION_REGISTRY_REGISTRATION_HPP
#define NEURALYZER_V2_RANGE_REDUCTION_REGISTRY_REGISTRATION_HPP

#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "ParamsValidation.hpp"
#include "RangeReductionRegistry.hpp"

#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

#include <any>
#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <typeindex>
#include <utility>

namespace Neuralyzer::Transforms::V2 {

template<typename Element, typename Scalar, typename Params>
void RangeReductionRegistry::registerReduction(
        std::string const & name,
        std::function<Scalar(std::span<Element const>, Params const &)> func,
        RangeReductionMetadata metadata) {

    // Create typed reduction
    auto reduction = std::make_shared<TypedRangeReduction<Element, Scalar, Params>>(std::move(func));

    // Complete metadata
    metadata.name = name;
    metadata.input_type = std::type_index(typeid(Element));
    metadata.output_type = std::type_index(typeid(Scalar));
    metadata.params_type = std::type_index(typeid(Params));
    metadata.input_type_name = typeid(Element).name();
    metadata.output_type_name = typeid(Scalar).name();
    metadata.params_type_name = typeid(Params).name();

    // Store reduction
    ReductionKey key{std::type_index(typeid(Element)), name};
    reductions_[key] = reduction;
    metadata_[name] = metadata;

    // Update lookup maps
    input_type_to_names_[std::type_index(typeid(Element))].push_back(name);
    output_type_to_names_[std::type_index(typeid(Scalar))].push_back(name);

    // Register parameter handling
    registerParamHandling<Element, Scalar, Params>(name);
}

template<typename Element, typename Scalar>
void RangeReductionRegistry::registerStatelessReduction(
        std::string const & name,
        std::function<Scalar(std::span<Element const>)> func,
        RangeReductionMetadata metadata) {

    // Wrap as parameterized with NoReductionParams
    auto wrapped = [f = std::move(func)](std::span<Element const> input,
                                         NoReductionParams const &) -> Scalar {
        return f(input);
    };

    registerReduction<Element, Scalar, NoReductionParams>(name, std::move(wrapped), metadata);
}

template<typename Element, typename Scalar, typename Params>
void RangeReductionRegistry::registerParamHandling(std::string const & name) {
    // Capture the reduction pointer for the factory
    ReductionKey key{std::type_index(typeid(Element)), name};
    auto reduction = std::dynamic_pointer_cast<TypedRangeReduction<Element, Scalar, Params>>(
            reductions_[key]);

    // Register factory that creates executor from JSON
    // Capture the reduction by value (shared_ptr copy)
    param_executor_factories_[name] =
            [reduction, name](std::string const & json)
            -> std::expected<std::unique_ptr<IRangeReductionParamExecutor>, PipelineError> {
        auto params = rfl::json::read<Params, rfl::DefaultIfMissing>(json);
        if (!params) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterParseError,
                    .operation_name = name,
                    .message = "Failed to parse reduction parameters: " +
                               std::string(params.error().what())});
        }
        if (auto err = parameter_schema::detail::validateFields(*params)) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterParseError,
                    .operation_name = name,
                    .message = "Invalid reduction parameters: " + *err});
        }
        if (auto err = detail::checkStructParamsValidation(*params)) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterParseError,
                    .operation_name = name,
                    .message = "Invalid reduction parameters: " + *err});
        }
        detail::normalizeParamsInPlace(*params);
        return std::make_unique<TypedRangeReductionParamExecutor<Element, Scalar, Params>>(
                reduction, std::move(*params));
    };

    // Register parameter deserializer (by params_type for lookup via metadata)
    auto params_type_index = std::type_index(typeid(Params));
    if (param_deserializers_with_error_.find(params_type_index) == param_deserializers_with_error_.end()) {
        auto diag_deserializer = [](std::string const & json) -> ParamDeserializationResult {
            auto result = rfl::json::read<Params, rfl::DefaultIfMissing>(json);
            if (!result) {
                return ParamDeserializationResult{
                        .value = {},
                        .error = std::string(result.error().what())};
            }
            if (auto err = parameter_schema::detail::validateFields(*result)) {
                return ParamDeserializationResult{
                        .value = {},
                        .error = std::move(*err)};
            }
            if (auto err = detail::checkStructParamsValidation(*result)) {
                return ParamDeserializationResult{
                        .value = {},
                        .error = std::move(*err)};
            }
            detail::normalizeParamsInPlace(*result);
            return ParamDeserializationResult{
                    .value = std::any{std::move(*result)},
                    .error = {}};
        };

        param_deserializers_with_error_[params_type_index] = diag_deserializer;
        param_deserializers_[params_type_index] = [diag_deserializer](std::string const & json) -> std::any {
            auto res = diag_deserializer(json);
            return res.has_value() ? std::move(res.value) : std::any{};
        };
    }

    if constexpr (!std::is_same_v<Params, NoReductionParams>) {
        if (param_serializers_.find(params_type_index) == param_serializers_.end()) {
            param_serializers_[params_type_index] = [](std::any const & any_val) -> std::string {
                if (auto const * typed = std::any_cast<Params>(&any_val)) {
                    return rfl::json::write(*typed);
                }
                return "{}";
            };
        }
    }

    // Store type triple for discovery
    ReductionTypeTriple triple{
            std::type_index(typeid(Element)),
            std::type_index(typeid(Scalar)),
            std::type_index(typeid(Params))};
    type_to_name_[triple] = name;
}

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_RANGE_REDUCTION_REGISTRY_REGISTRATION_HPP

/**
 * @file ElementRegistryRegistration.hpp
 * @brief Out-of-line registration templates and RAII helpers for ElementRegistry
 *
 * Isolates heavy `reflect-cpp` JSON serialization/deserialization, `ParameterSchema` extraction,
 * and pre-bound `TypedParamExecutor` factory synthesis into a registration-only header so callers
 * that merely query or execute transforms via `ElementRegistry.hpp` avoid template bloat.
 *
 * @note Include only in translation units that register transforms; runtime query and pipeline
 *       execution live in `ElementRegistry.hpp` and `TransformPipeline.hpp`.
 */
#ifndef NEURALYZER_V2_ELEMENT_REGISTRY_REGISTRATION_HPP
#define NEURALYZER_V2_ELEMENT_REGISTRY_REGISTRATION_HPP

#include "ElementRegistry.hpp"
#include "ParameterSchema/ExtractParameterSchema.hpp"// extractParameterSchema
#include "ParamsValidation.hpp"
#include "TransformCouplingCatalog.hpp"
#include "detail/PipelineStep.hpp"

#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>
#include <rfl/to_view.hpp>

#include <any>
#include <cmath>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <typeindex>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

namespace detail {

template<typename Params>
[[nodiscard]] std::string serializeParamsJsonAllowingNonFinite(Params const & typed) {
    if constexpr (!std::is_empty_v<Params> && std::is_copy_constructible_v<Params>) {
        Params sanitized = typed;
        rfl::to_view(sanitized).apply([](auto & field) {
            using PtrT = std::remove_cvref_t<decltype(field.value())>;
            using FieldT = std::remove_cv_t<std::remove_pointer_t<PtrT>>;
            if constexpr (std::is_same_v<FieldT, float>) {
                if (!std::isfinite(*field.value())) {
                    *field.value() = 0.0f;
                }
            } else if constexpr (std::is_same_v<FieldT, double>) {
                if (!std::isfinite(*field.value())) {
                    *field.value() = 0.0;
                }
            } else if constexpr (std::is_same_v<FieldT, std::optional<float>> ||
                                 std::is_same_v<FieldT, std::optional<double>>) {
                if (field.value()->has_value() && !std::isfinite(**field.value())) {
                    field.value()->reset();
                }
            }
        });
        return rfl::json::write(sanitized, YYJSON_WRITE_INF_AND_NAN_AS_NULL);
    } else {
        return rfl::json::write(typed, YYJSON_WRITE_INF_AND_NAN_AS_NULL);
    }
}

template<typename Params>
void registerCouplingStencilIfProvided(
        std::string const & name,
        std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil) {
    if (!coupling_stencil) {
        return;
    }
    TransformCouplingCatalog::instance().registerExtractor(
            name,
            [name, fn = std::move(coupling_stencil)](
                    std::string_view const params_json) -> Entity::Lineage::CouplingStencil {
                if (params_json.empty() || params_json == "{}") {
                    return fn(Params{});
                }
                auto const any_params = ElementRegistry::instance().deserializeParameters(
                        name, std::string{params_json});
                if (auto const * typed = std::any_cast<Params>(&any_params)) {
                    return fn(*typed);
                }
                return fn(Params{});
            });
}

}// namespace detail

// ============================================================================
// Single-Input Transform Registration
// ============================================================================

template<typename In, typename Out, typename Params>
void ElementRegistry::registerTransform(
        std::string const & name,
        std::function<Out(In const &, Params const &)> func,
        TransformMetadata metadata,
        std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil) {
    registerContextTransform<In, Out, Params>(
            name,
            [f = std::move(func)](In const & in, Params const & p, ComputeContext const &) -> Out {
                return f(in, p);
            },
            std::move(metadata),
            std::move(coupling_stencil));
}

template<typename In, typename Out, typename Params>
void ElementRegistry::registerContextTransform(
        std::string const & name,
        std::function<Out(In const &, Params const &, ComputeContext const &)> func,
        TransformMetadata metadata,
        std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil) {
    static_assert(is_valid_element_input_v<In>,
                  "Element transform input type must belong to ElementVariant (or a tuple of ElementVariant types)");
    static_assert(is_in_variant_v<Out, ElementVariant>,
                  "Element transform output type must belong to ElementVariant");

    // Create typed transform preserving full ComputeContext forwarding
    auto transform = std::make_shared<TypedTransform<In, Out, Params>>(std::move(func));

    // Complete metadata
    metadata.name = name;
    metadata.input_type = std::type_index(typeid(In));
    metadata.output_type = std::type_index(typeid(Out));
    metadata.params_type = std::type_index(typeid(Params));
    metadata.is_multi_input = false;
    metadata.input_arity = 1;

    // Store transform (type-erased)
    auto key = std::make_pair(std::type_index(typeid(In)), name);
    transforms_[key] = transform;

    // Store metadata
    metadata_[name] = metadata;

    // Update type index maps
    input_type_to_names_[std::type_index(typeid(In))].push_back(name);
    output_type_to_names_[std::type_index(typeid(Out))].push_back(name);

    // Auto-register all parameter-related factories (JSON, validator, executor, PipelineStep)
    registerParamDeserializerIfNeeded<In, Out, Params>(metadata.annotate_schema);

    // Pre-bind named typed executor factory capturing `transform` directly (0 per-element hash lookups)
    TypeTriple const triple{typeid(In), typeid(Out), typeid(Params)};
    named_typed_executor_factories_[std::make_pair(triple, name)] =
            [transform](std::any const & params_any) -> std::unique_ptr<IParamExecutor> {
        auto const * params = std::any_cast<Params>(&params_any);
        if (params == nullptr || detail::checkStructParamsValidation(*params).has_value()) {
            return nullptr;
        }
        return std::make_unique<TypedParamExecutor<In, Out, Params>>(transform, *params);
    };

    // Register container operations for input and output types
    registerContainerOps<In>();
    registerContainerOps<Out>();

    detail::registerCouplingStencilIfProvided<Params>(name, std::move(coupling_stencil));
}

template<typename In, typename Out>
void ElementRegistry::registerTransform(
        std::string const & name,
        std::function<Out(In const &)> func,
        TransformMetadata metadata) {

    registerTransform<In, Out, NoParams>(
            name,
            [f = std::move(func)](In const & in, NoParams const &) { return f(in); },
            metadata);
}

// ============================================================================
// Time-Grouped Transform Registration (M→N per time)
// ============================================================================

template<typename In, typename Out, typename Params>
void ElementRegistry::registerTimeGroupedTransform(
        std::string const & name,
        std::function<std::vector<Out>(std::span<In const>, Params const &)> func,
        TransformMetadata metadata,
        std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil) {
    static_assert(is_in_variant_v<In, ElementVariant>,
                  "Time-grouped transform input type must belong to ElementVariant");
    static_assert(is_in_variant_v<Out, ElementVariant>,
                  "Time-grouped transform output type must belong to ElementVariant");

    // Create typed transform
    auto transform = std::make_shared<TypedTimeGroupedTransform<In, Out, Params>>(std::move(func));

    // Complete metadata
    metadata.name = name;
    metadata.input_type = std::type_index(typeid(In));
    metadata.output_type = std::type_index(typeid(Out));
    metadata.params_type = std::type_index(typeid(Params));
    metadata.is_multi_input = false;
    metadata.input_arity = 1;
    metadata.is_time_grouped = true;

    // Store transform (type-erased)
    auto key = std::make_pair(std::type_index(typeid(In)), name);
    time_grouped_transforms_[key] = transform;

    // Store metadata
    metadata_[name] = metadata;

    // Update type index maps
    input_type_to_names_[std::type_index(typeid(In))].push_back(name);
    output_type_to_names_[std::type_index(typeid(Out))].push_back(name);

    // Auto-register all parameter-related factories
    registerParamDeserializerIfNeeded<In, Out, Params>(metadata.annotate_schema);

    // Pre-bind named time-grouped executor factory capturing `transform` directly
    TypeTriple const triple{typeid(In), typeid(Out), typeid(Params)};
    named_time_grouped_executor_factories_[std::make_pair(triple, name)] =
            [transform](std::any const & params_any) -> std::unique_ptr<ITimeGroupedParamExecutor> {
        auto const * params = std::any_cast<Params>(&params_any);
        if (params == nullptr || detail::checkStructParamsValidation(*params).has_value()) {
            return nullptr;
        }
        return std::make_unique<TypedTimeGroupedParamExecutor<In, Out, Params>>(
                transform, *params);
    };

    // Register container operations for input and output types
    registerContainerOps<In>();
    registerContainerOps<Out>();

    detail::registerCouplingStencilIfProvided<Params>(name, std::move(coupling_stencil));
}

template<typename In, typename Out>
void ElementRegistry::registerTimeGroupedTransform(
        std::string const & name,
        std::function<std::vector<Out>(std::span<In const>)> func,
        TransformMetadata metadata) {

    registerTimeGroupedTransform<In, Out, NoParams>(
            name,
            [f = std::move(func)](std::span<In const> in, NoParams const &) { return f(in); },
            metadata);
}

// ============================================================================
// Multi-Input Transform Registration
// ============================================================================

template<typename In1, typename In2, typename Out, typename Params>
void ElementRegistry::registerBinaryTransform(
        std::string const & name,
        std::function<Out(In1 const &, In2 const &, Params const &)> func,
        TransformMetadata metadata,
        std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil) {
    static_assert(is_in_variant_v<In1, ElementVariant> && is_in_variant_v<In2, ElementVariant>,
                  "Binary element transform input types must belong to ElementVariant");
    static_assert(is_in_variant_v<Out, ElementVariant>,
                  "Binary element transform output type must belong to ElementVariant");

    // Wrap as tuple-input function
    auto wrapped = [f = std::move(func)](
                           std::tuple<In1, In2> const & inputs,
                           Params const & params) -> Out {
        return f(std::get<0>(inputs), std::get<1>(inputs), params);
    };

    using TupleIn = std::tuple<In1, In2>;
    auto transform = std::make_shared<TypedTransform<TupleIn, Out, Params>>(wrapped);

    // Complete metadata
    metadata.name = name;
    metadata.input_type = std::type_index(typeid(TupleIn));
    metadata.output_type = std::type_index(typeid(Out));
    metadata.params_type = std::type_index(typeid(Params));
    metadata.is_multi_input = true;
    metadata.input_arity = 2;
    metadata.individual_input_types = {
            std::type_index(typeid(In1)),
            std::type_index(typeid(In2))};

    // Store
    auto key = std::make_pair(std::type_index(typeid(TupleIn)), name);
    transforms_[key] = transform;
    metadata_[name] = metadata;

    // Update maps (both individual types point to this transform)
    input_type_to_names_[std::type_index(typeid(In1))].push_back(name);
    input_type_to_names_[std::type_index(typeid(In2))].push_back(name);
    output_type_to_names_[std::type_index(typeid(Out))].push_back(name);

    // Auto-register all parameter-related factories
    // For binary transforms, use the tuple input type
    registerParamDeserializerIfNeeded<TupleIn, Out, Params>(metadata.annotate_schema);

    TypeTriple const triple{typeid(TupleIn), typeid(Out), typeid(Params)};
    named_typed_executor_factories_[std::make_pair(triple, name)] =
            [transform](std::any const & params_any) -> std::unique_ptr<IParamExecutor> {
        auto const * params = std::any_cast<Params>(&params_any);
        if (params == nullptr) {
            return nullptr;
        }
        return std::make_unique<TypedParamExecutor<TupleIn, Out, Params>>(
                transform, *params);
    };

    detail::registerCouplingStencilIfProvided<Params>(name, std::move(coupling_stencil));
}

// ============================================================================
// Container Transform Registration
// ============================================================================

template<typename InContainer, typename OutContainer, typename Params>
void ElementRegistry::registerContainerTransform(
        std::string const & name,
        std::function<std::shared_ptr<OutContainer>(
                InContainer const &,
                Params const &,
                ComputeContext const &)>
                func,
        ContainerTransformMetadata metadata,
        std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil) {
    static_assert(is_in_variant_v<std::shared_ptr<InContainer>, DataTypeVariant>,
                  "Container transform input type must belong to DataTypeVariant");
    static_assert(is_in_variant_v<std::shared_ptr<OutContainer>, DataTypeVariant>,
                  "Container transform output type must belong to DataTypeVariant");

    // Create typed transform wrapper
    auto transform = std::make_shared<TypedContainerTransform<InContainer, OutContainer, Params>>(
            std::move(func));

    // Complete metadata
    metadata.name = name;
    metadata.input_container_type = typeid(InContainer);
    metadata.output_container_type = typeid(OutContainer);
    metadata.params_type = typeid(Params);
    metadata.input_type_name = typeid(InContainer).name();
    metadata.output_type_name = typeid(OutContainer).name();
    metadata.params_type_name = typeid(Params).name();

    // Store (separate from element transforms)
    auto key = std::make_pair(std::type_index(typeid(InContainer)), name);
    container_transforms_[key] = transform;
    container_metadata_[name] = metadata;

    // Update lookup maps
    container_input_to_names_[typeid(InContainer)].push_back(name);
    container_output_to_names_[typeid(OutContainer)].push_back(name);

    // Register parameter deserializer and executor factory
    registerContainerParamHandling<InContainer, OutContainer, Params>(metadata.annotate_schema);

    detail::registerCouplingStencilIfProvided<Params>(name, std::move(coupling_stencil));
}

template<typename InContainer1, typename InContainer2, typename OutContainer, typename Params>
void ElementRegistry::registerBinaryContainerTransform(
        std::string const & name,
        std::function<std::shared_ptr<OutContainer>(
                InContainer1 const &,
                InContainer2 const &,
                Params const &,
                ComputeContext const &)>
                func,
        ContainerTransformMetadata metadata,
        std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil) {
    static_assert(is_in_variant_v<std::shared_ptr<InContainer1>, DataTypeVariant> &&
                          is_in_variant_v<std::shared_ptr<InContainer2>, DataTypeVariant>,
                  "Binary container transform input types must belong to DataTypeVariant");
    static_assert(is_in_variant_v<std::shared_ptr<OutContainer>, DataTypeVariant>,
                  "Binary container transform output type must belong to DataTypeVariant");

    // Wrap as tuple-input function (consistent with element-level)
    // Use tuple of references to avoid copying large containers
    auto wrapped = [f = std::move(func)](
                           std::tuple<InContainer1 &, InContainer2 &> const & inputs,
                           Params const & params,
                           ComputeContext const & ctx) -> std::shared_ptr<OutContainer> {
        return f(std::get<0>(inputs), std::get<1>(inputs), params, ctx);
    };

    using TupleIn = std::tuple<InContainer1 &, InContainer2 &>;
    auto transform = std::make_shared<TypedContainerTransform<TupleIn, OutContainer, Params>>(
            wrapped);

    // Complete metadata
    metadata.name = name;
    metadata.input_container_type = typeid(TupleIn);
    metadata.output_container_type = typeid(OutContainer);
    metadata.params_type = typeid(Params);
    metadata.is_multi_input = true;
    metadata.input_arity = 2;
    metadata.individual_input_types = {
            std::type_index(typeid(InContainer1)),
            std::type_index(typeid(InContainer2))};
    metadata.input_type_name = std::string("std::tuple<") +
                               typeid(InContainer1).name() + ", " +
                               typeid(InContainer2).name() + ">";
    metadata.output_type_name = typeid(OutContainer).name();
    metadata.params_type_name = typeid(Params).name();

    // Store
    auto key = std::make_pair(std::type_index(typeid(TupleIn)), name);
    container_transforms_[key] = transform;
    container_metadata_[name] = metadata;

    // Update maps (both individual types point to this transform)
    container_input_to_names_[typeid(InContainer1)].push_back(name);
    container_input_to_names_[typeid(InContainer2)].push_back(name);
    container_output_to_names_[typeid(OutContainer)].push_back(name);

    // Register parameter handling
    registerContainerParamHandling<TupleIn, OutContainer, Params>(metadata.annotate_schema);

    detail::registerCouplingStencilIfProvided<Params>(name, std::move(coupling_stencil));
}

// ============================================================================
// Private Parameter Handling Helpers
// ============================================================================

template<typename In, typename Out, typename Params>
void ElementRegistry::registerParamDeserializerIfNeeded(
        std::function<void(ParameterSchema &)> annotate_schema) {
    auto type_idx = std::type_index(typeid(Params));

    // Only register deserializer/validator if not already present (per Params type)
    if (param_deserializers_with_error_.find(type_idx) == param_deserializers_with_error_.end()) {
        // 1. Register diagnostic JSON deserializer using reflect-cpp + FieldTypes validation
        auto diag_deserializer = [](std::string const & json_str) -> ParamDeserializationResult {
            auto result = rfl::json::read<Params, rfl::DefaultIfMissing>(json_str);
            if (!result) {
                return ParamDeserializationResult{
                        .value = {},
                        .error = std::string(result.error().what())};
            }
            if (auto err = parameter_schema::detail::validateFields(result.value())) {
                return ParamDeserializationResult{
                        .value = {},
                        .error = std::move(*err)};
            }
            if (auto err = detail::checkStructParamsValidation(result.value())) {
                return ParamDeserializationResult{
                        .value = {},
                        .error = std::move(*err)};
            }
            detail::normalizeParamsInPlace(result.value());
            return ParamDeserializationResult{
                    .value = std::any{std::move(result.value())},
                    .error = {}};
        };

        param_deserializers_with_error_[type_idx] = diag_deserializer;
        param_deserializers_[type_idx] = [diag_deserializer](std::string const & json_str) -> std::any {
            auto res = diag_deserializer(json_str);
            return res.has_value() ? std::move(res.value) : std::any{};
        };

        // 2. Register validator and canonical JSON serializer for this parameter type
        param_validators_[type_idx] = [](std::any const & params_any) -> bool {
            auto const * typed = std::any_cast<Params>(&params_any);
            return typed != nullptr && !detail::checkStructParamsValidation(*typed).has_value();
        };

        param_serializers_[type_idx] = [](std::any const & params_any) -> std::string {
            if (auto const * typed = std::any_cast<Params>(&params_any)) {
                return detail::serializeParamsJsonAllowingNonFinite(*typed);
            }
            return "{}";
        };
    }

    // 3. Register parameter schema factory for auto-generated UI
    if (annotate_schema) {
        schema_factories_[type_idx] = [annotator = std::move(annotate_schema)]() -> ParameterSchema {
            return parameter_schema::detail::extractParameterSchema<Params>(annotator);
        };
        if (schema_cache_mutex_) {
            std::unique_lock const lock(*schema_cache_mutex_);
            schema_cache_.erase(type_idx);
        } else {
            schema_cache_.erase(type_idx);
        }
    } else if (schema_factories_.find(type_idx) == schema_factories_.end()) {
        schema_factories_[type_idx] = []() -> ParameterSchema {
            return parameter_schema::detail::extractParameterSchema<Params>(
                    parameter_schema::detail::NoUIHints);
        };
    }

    // Register PipelineStep factory for JSON pipeline loading
    registerPipelineStepFactoryFor<Params>();

    // Register default type-triple executor factories without populating custom override maps
    TypeTriple const triple{typeid(In), typeid(Out), typeid(Params)};
    typed_executor_factories_[triple] =
            [](std::any const & params_any) -> std::unique_ptr<IParamExecutor> {
        auto const * params = std::any_cast<Params>(&params_any);
        if (params == nullptr || detail::checkStructParamsValidation(*params).has_value()) {
            return nullptr;
        }
        return std::make_unique<TypedParamExecutor<In, Out, Params>>(*params);
    };

    if constexpr (!is_tuple_v<In>) {
        time_grouped_executor_factories_[triple] =
                [](std::any const & params_any) -> std::unique_ptr<ITimeGroupedParamExecutor> {
            auto const * params = std::any_cast<Params>(&params_any);
            if (params == nullptr || detail::checkStructParamsValidation(*params).has_value()) {
                return nullptr;
            }
            return std::make_unique<TypedTimeGroupedParamExecutor<In, Out, Params>>(*params);
        };
    }
}

template<typename InContainer, typename OutContainer, typename Params>
void ElementRegistry::registerContainerParamHandling(
        std::function<void(ParameterSchema &)> annotate_schema) {
    // Register JSON deserializer (reuse element system if not exists)
    auto type_idx = std::type_index(typeid(Params));
    if (param_deserializers_with_error_.find(type_idx) == param_deserializers_with_error_.end()) {
        auto diag_deserializer = [](std::string const & json_str) -> ParamDeserializationResult {
            auto result = rfl::json::read<Params, rfl::DefaultIfMissing>(json_str);
            if (!result) {
                return ParamDeserializationResult{
                        .value = {},
                        .error = std::string(result.error().what())};
            }
            if (auto err = parameter_schema::detail::validateFields(result.value())) {
                return ParamDeserializationResult{
                        .value = {},
                        .error = std::move(*err)};
            }
            if (auto err = detail::checkStructParamsValidation(result.value())) {
                return ParamDeserializationResult{
                        .value = {},
                        .error = std::move(*err)};
            }
            detail::normalizeParamsInPlace(result.value());
            return ParamDeserializationResult{
                    .value = std::any{std::move(result.value())},
                    .error = {}};
        };

        param_deserializers_with_error_[type_idx] = diag_deserializer;
        param_deserializers_[type_idx] = [diag_deserializer](std::string const & json_str) -> std::any {
            auto res = diag_deserializer(json_str);
            return res.has_value() ? std::move(res.value) : std::any{};
        };

        param_validators_[type_idx] = [](std::any const & params_any) -> bool {
            auto const * typed = std::any_cast<Params>(&params_any);
            return typed != nullptr && !detail::checkStructParamsValidation(*typed).has_value();
        };

        param_serializers_[type_idx] = [](std::any const & params_any) -> std::string {
            if (auto const * typed = std::any_cast<Params>(&params_any)) {
                return detail::serializeParamsJsonAllowingNonFinite(*typed);
            }
            return "{}";
        };
    }

    // Register parameter schema factory for auto-generated UI
    if (annotate_schema) {
        schema_factories_[type_idx] = [annotator = std::move(annotate_schema)]() -> ParameterSchema {
            return parameter_schema::detail::extractParameterSchema<Params>(annotator);
        };
        if (schema_cache_mutex_) {
            std::unique_lock const lock(*schema_cache_mutex_);
            schema_cache_.erase(type_idx);
        } else {
            schema_cache_.erase(type_idx);
        }
    } else if (schema_factories_.find(type_idx) == schema_factories_.end()) {
        schema_factories_[type_idx] = []() -> ParameterSchema {
            return parameter_schema::detail::extractParameterSchema<Params>(
                    parameter_schema::detail::NoUIHints);
        };
    }

    // Register PipelineStep factory for JSON pipeline loading
    registerPipelineStepFactoryFor<Params>();

    // Only register IContainerExecutor factory for single-input transforms
    // Binary transforms (tuple inputs) require specialized execution paths
    // because DataTypeVariant doesn't contain tuple types
    if constexpr (!is_tuple_v<InContainer>) {
        TypeTriple key{typeid(InContainer), typeid(OutContainer), typeid(Params)};

        // Store factory that creates type-erased IContainerExecutor
        // This is used for dynamic dispatch in DataManagerPipelineExecutor
        container_executor_factories_[key] = [](std::any const & params_any) -> std::shared_ptr<IContainerExecutor> {
            auto const * params = std::any_cast<Params>(&params_any);
            if (params == nullptr || detail::checkStructParamsValidation(*params).has_value()) {
                return nullptr;
            }
            return std::make_shared<TypedContainerExecutor<InContainer, OutContainer, Params>>(
                    *params);
        };
    }
}

// ============================================================================
// Compile-Time Registration Helpers
// ============================================================================

/**
 * @brief RAII helper for compile-time transform registration
 *
 * This class is designed to be instantiated as a static variable,
 * triggering registration during static initialization.
 *
 * Example usage:
 * ```cpp
 * namespace {
 *     auto const register_mask_area = RegisterTransform<Mask2D, float, MaskAreaParams>(
 *         "CalculateMaskArea",
 *         calculateMaskArea,
 *         TransformMetadata{
 *             .description = "Calculate mask area",
 *             .category = "Image Processing"
 *         }
 *     );
 * }
 * ```
 */
template<typename In, typename Out, typename Params>
class RegisterTransform {
public:
    RegisterTransform(
            std::string const & name,
            std::function<Out(In const &, Params const &)> func,
            TransformMetadata metadata = {},
            std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil = {}) {
        ElementRegistry::instance().registerTransform<In, Out, Params>(
                name, std::move(func), std::move(metadata), std::move(coupling_stencil));
    }
};

/**
 * @brief RAII helper for compile-time stateless transform registration
 */
template<typename In, typename Out>
class RegisterStatelessTransform {
public:
    RegisterStatelessTransform(
            std::string const & name,
            std::function<Out(In const &)> func,
            TransformMetadata metadata = {}) {
        ElementRegistry::instance().registerTransform<In, Out>(
                name, std::move(func), std::move(metadata));
    }
};

/**
 * @brief RAII helper for compile-time context-aware transform registration
 */
template<typename In, typename Out, typename Params>
class RegisterContextTransform {
public:
    RegisterContextTransform(
            std::string const & name,
            std::function<Out(In const &, Params const &, ComputeContext const &)> func,
            TransformMetadata metadata = {},
            std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil = {}) {
        ElementRegistry::instance().registerContextTransform<In, Out, Params>(
                name, std::move(func), std::move(metadata), std::move(coupling_stencil));
    }
};

/**
 * @brief RAII helper for compile-time time-grouped transform registration
 */
template<typename In, typename Out, typename Params>
class RegisterTimeGroupedTransform {
public:
    RegisterTimeGroupedTransform(
            std::string const & name,
            std::function<std::vector<Out>(std::span<In const>, Params const &)> func,
            TransformMetadata metadata = {},
            std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil = {}) {
        ElementRegistry::instance().registerTimeGroupedTransform<In, Out, Params>(
                name, std::move(func), std::move(metadata), std::move(coupling_stencil));
    }
};

/**
 * @brief RAII helper for compile-time stateless time-grouped transform registration
 */
template<typename In, typename Out>
class RegisterStatelessTimeGroupedTransform {
public:
    RegisterStatelessTimeGroupedTransform(
            std::string const & name,
            std::function<std::vector<Out>(std::span<In const>)> func,
            TransformMetadata metadata = {}) {
        ElementRegistry::instance().registerTimeGroupedTransform<In, Out>(
                name, std::move(func), std::move(metadata));
    }
};

/**
 * @brief RAII helper for compile-time context-aware time-grouped transform registration
 */
template<typename In, typename Out, typename Params>
class RegisterContextTimeGroupedTransform {
public:
    RegisterContextTimeGroupedTransform(
            std::string const & name,
            std::function<std::vector<Out>(std::span<In const>, Params const &, ComputeContext const &)> func,
            TransformMetadata metadata = {},
            std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil = {}) {
        // Wrap the context-aware function to match the expected signature
        auto wrapped = [func](std::span<In const> inputs, Params const & p) -> std::vector<Out> {
            ComputeContext ctx;// Default context
            return func(inputs, p, ctx);
        };
        ElementRegistry::instance().registerTimeGroupedTransform<In, Out, Params>(
                name, wrapped, std::move(metadata), std::move(coupling_stencil));
    }
};

/**
 * @brief RAII helper for compile-time binary transform registration
 *
 * Registers a transform that takes two separate inputs.
 */
template<typename In1, typename In2, typename Out, typename Params>
class RegisterBinaryTransform {
public:
    RegisterBinaryTransform(
            std::string const & name,
            std::function<Out(In1 const &, In2 const &, Params const &)> func,
            TransformMetadata metadata = {},
            std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil = {}) {
        ElementRegistry::instance().registerBinaryTransform<In1, In2, Out, Params>(
                name, std::move(func), std::move(metadata), std::move(coupling_stencil));
    }
};

/**
 * @brief RAII helper for compile-time container transform registration
 *
 * Registers a container-level transform that operates on entire containers.
 */
template<typename InContainer, typename OutContainer, typename Params>
class RegisterContainerTransform {
public:
    RegisterContainerTransform(
            std::string const & name,
            std::function<std::shared_ptr<OutContainer>(
                    InContainer const &,
                    Params const &,
                    ComputeContext const &)>
                    func,
            ContainerTransformMetadata metadata = {},
            std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil = {}) {
        ElementRegistry::instance().registerContainerTransform<InContainer, OutContainer, Params>(
                name, std::move(func), std::move(metadata), std::move(coupling_stencil));
    }
};

/**
 * @brief RAII helper for compile-time binary container transform registration
 *
 * Registers a container-level transform that takes two containers as input.
 */
template<typename InContainer1, typename InContainer2, typename OutContainer, typename Params>
class RegisterBinaryContainerTransform {
public:
    RegisterBinaryContainerTransform(
            std::string const & name,
            std::function<std::shared_ptr<OutContainer>(
                    InContainer1 const &,
                    InContainer2 const &,
                    Params const &,
                    ComputeContext const &)>
                    func,
            ContainerTransformMetadata metadata = {},
            std::function<Entity::Lineage::CouplingStencil(Params const &)> coupling_stencil = {}) {
        ElementRegistry::instance().registerBinaryContainerTransform<InContainer1, InContainer2, OutContainer, Params>(
                name, std::move(func), std::move(metadata), std::move(coupling_stencil));
    }
};

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_ELEMENT_REGISTRY_REGISTRATION_HPP

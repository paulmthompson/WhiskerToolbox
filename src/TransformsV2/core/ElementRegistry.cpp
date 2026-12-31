#include "ElementRegistry.hpp"

#include "DataManager/utils/ContainerTypeIndex.hpp"

#include <algorithm>
#include <mutex>
#include <shared_mutex>

namespace Neuralyzer::Transforms::V2 {

// ========================================================================
// Container Transform Registration and Execution
// ========================================================================

bool ElementRegistry::isContainerTransform(std::string const & name) const {
    return container_metadata_.find(name) != container_metadata_.end();
}

ContainerTransformMetadata const * ElementRegistry::getContainerMetadata(std::string const & name) const {
    auto it = container_metadata_.find(name);
    return (it != container_metadata_.end()) ? &it->second : nullptr;
}

std::vector<std::string> ElementRegistry::getContainerTransformsForInputType(std::type_index input_type) const {
    auto it = container_input_to_names_.find(input_type);
    if (it != container_input_to_names_.end()) {
        return it->second;
    }
    return {};
}

std::shared_ptr<IContainerExecutor> ElementRegistry::createContainerExecutor(
        std::string const & name,
        std::any const & params_any) const {

    auto const * meta = getContainerMetadata(name);
    if (!meta) {
        return nullptr;
    }

    TypeTriple const key{
            .input_type = meta->input_container_type,
            .output_type = meta->output_container_type,
            .params_type = meta->params_type};

    auto factory_it = container_executor_factories_.find(key);
    if (factory_it == container_executor_factories_.end()) {
        return nullptr;
    }

    return factory_it->second(params_any);
}

std::expected<DataTypeVariant, PipelineError> ElementRegistry::executeContainerTransformDynamic(
        std::string const & name,
        DataTypeVariant const & input_variant,
        std::any const & params_any,
        ComputeContext const & ctx) const {

    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .operation_name = name,
                .message = "Computation cancelled"});
    }

    if (!getContainerMetadata(name)) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnknownTransform,
                .operation_name = name,
                .message = "Container transform not found: " + name});
    }

    auto executor = createContainerExecutor(name, params_any);
    if (!executor) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ParameterParseError,
                .operation_name = name,
                .message = "Failed to create container executor (parameter type mismatch): " + name});
    }

    return executor->execute(name, input_variant, ctx);
}

// ========================================================================
// Query Interface
// ========================================================================

std::vector<std::string> ElementRegistry::getTransformsForInputType(std::type_index input_type) const {
    auto it = input_type_to_names_.find(input_type);
    if (it != input_type_to_names_.end()) {
        return it->second;
    }
    return {};
}

std::vector<std::string> ElementRegistry::getTransformsForOutputType(std::type_index output_type) const {
    auto it = output_type_to_names_.find(output_type);
    if (it != output_type_to_names_.end()) {
        return it->second;
    }
    return {};
}

TransformMetadata const * ElementRegistry::getMetadata(std::string const & name) const {
    auto it = metadata_.find(name);
    return (it != metadata_.end()) ? &it->second : nullptr;
}

// ========================================================================
// Parameter Schema Query
// ========================================================================


ParameterSchema const * ElementRegistry::getParameterSchema(std::string const & transform_name) const {
    // Find the params type_index from either element or container metadata
    std::type_index params_type = typeid(void);

    auto const * element_meta = getMetadata(transform_name);
    if (element_meta) {
        params_type = element_meta->params_type;
    } else {
        auto const * container_meta = getContainerMetadata(transform_name);
        if (container_meta) {
            params_type = container_meta->params_type;
        } else {
            return nullptr;
        }
    }

    return getParameterSchemaByType(params_type);
}

ParameterSchema const * ElementRegistry::getParameterSchemaByType(std::type_index params_type) const {
    if (schema_cache_mutex_) {
        std::shared_lock const read_lock(*schema_cache_mutex_);
        if (auto const it = schema_cache_.find(params_type); it != schema_cache_.end()) {
            return &it->second;
        }
    } else if (auto const it = schema_cache_.find(params_type); it != schema_cache_.end()) {
        return &it->second;
    }

    // Generate outside the write lock so schema extraction never contends or deadlocks.
    auto const factory_it = schema_factories_.find(params_type);
    if (factory_it == schema_factories_.end()) {
        return nullptr;
    }

    ParameterSchema built = factory_it->second();
    if (schema_cache_mutex_) {
        std::unique_lock const write_lock(*schema_cache_mutex_);
        auto [cache_it, _] = schema_cache_.try_emplace(params_type, std::move(built));
        return &cache_it->second;
    }

    auto [cache_it, _] = schema_cache_.try_emplace(params_type, std::move(built));
    return &cache_it->second;
}

bool ElementRegistry::hasTransform(std::string const & name) const {
    return metadata_.find(name) != metadata_.end() ||
           container_metadata_.find(name) != container_metadata_.end();
}

bool ElementRegistry::hasElementTransform(std::string const & name) const {
    return metadata_.find(name) != metadata_.end();
}

std::vector<std::string> ElementRegistry::getAllTransformNames() const {
    std::vector<std::string> names;
    names.reserve(metadata_.size());
    for (auto const & [name, _]: metadata_) {
        names.push_back(name);
    }
    return names;
}

std::vector<std::string> ElementRegistry::getAllContainerTransformNames() const {
    std::vector<std::string> names;
    names.reserve(container_metadata_.size());
    for (auto const & [name, _]: container_metadata_) {
        names.push_back(name);
    }
    return names;
}

bool ElementRegistry::isMultiInputTransform(std::string const & name) const {
    if (auto const * cmeta = getContainerMetadata(name)) {
        return cmeta->is_multi_input;
    }
    if (auto const * emeta = getMetadata(name)) {
        return emeta->is_multi_input;
    }
    return false;
}

bool ElementRegistry::isExpensiveTransform(std::string const & name) const {
    if (auto const * cmeta = getContainerMetadata(name)) {
        return cmeta->is_expensive;
    }
    if (auto const * emeta = getMetadata(name)) {
        return emeta->is_expensive;
    }
    return false;
}

std::vector<std::string> ElementRegistry::getCompatibleTransformsForContainer(
        std::type_index const container_type,
        bool const include_multi_input) const {
    std::vector<std::string> candidates;

    for (std::string const & cname: getContainerTransformsForInputType(container_type)) {
        if (include_multi_input || !isMultiInputTransform(cname)) {
            candidates.push_back(cname);
        }
    }

    auto const is_liftable_elem = [](std::type_index const elem_t) noexcept {
        return elem_t == typeid(float) || elem_t == typeid(Mask2D) ||
               elem_t == typeid(Line2D) || elem_t == typeid(Point2D<float>);
    };

    if (auto const elem_type = TypeTraits::TypeIndexMapper::tryContainerToElement(container_type);
        elem_type.has_value() && is_liftable_elem(*elem_type)) {
        for (std::string const & ename: getTransformsForInputType(*elem_type)) {
            auto const * emeta = getMetadata(ename);
            if (emeta != nullptr && is_liftable_elem(emeta->output_type) &&
                (include_multi_input || !isMultiInputTransform(ename))) {
                candidates.push_back(ename);
            }
        }
    }

    std::ranges::sort(candidates);
    auto const dedup = std::ranges::unique(candidates);
    candidates.erase(dedup.begin(), dedup.end());
    return candidates;
}

ParamDeserializationResult ElementRegistry::deserializeParametersWithError(
        std::string const & transform_name,
        std::string const & json_str) const {
    // Get metadata to find parameter type - check both element and container transforms
    std::type_index params_type = typeid(void);

    auto const * element_metadata = getMetadata(transform_name);
    if (element_metadata) {
        params_type = element_metadata->params_type;
    } else {
        auto const * container_metadata = getContainerMetadata(transform_name);
        if (container_metadata) {
            params_type = container_metadata->params_type;
        } else {
            return ParamDeserializationResult{
                    .value = {},
                    .error = "Transform '" + transform_name + "' not found in registry"};
        }
    }

    // Prefer diagnostic deserializer when registered
    if (auto diag_it = param_deserializers_with_error_.find(params_type);
        diag_it != param_deserializers_with_error_.end()) {
        return diag_it->second(json_str);
    }

    // Fallback for legacy custom registerParamDeserializer() registrations
    auto it = param_deserializers_.find(params_type);
    if (it == param_deserializers_.end()) {
        return ParamDeserializationResult{
                .value = {},
                .error = "No parameter deserializer registered for transform '" + transform_name + "'"};
    }

    auto value = it->second(json_str);
    if (!value.has_value()) {
        return ParamDeserializationResult{
                .value = {},
                .error = "Failed to deserialize parameters for transform '" + transform_name + "'"};
    }
    return ParamDeserializationResult{.value = std::move(value), .error = {}};
}

std::optional<std::string> ElementRegistry::validateParametersJson(
        std::string const & transform_name,
        std::string const & json_str) const {
    auto res = deserializeParametersWithError(transform_name, json_str);
    if (res.has_value()) {
        return std::nullopt;
    }
    return res.error;
}

std::any ElementRegistry::deserializeParameters(
        std::string const & transform_name,
        std::string const & json_str) const {
    auto res = deserializeParametersWithError(transform_name, json_str);
    return res.has_value() ? std::move(res.value) : std::any{};
}

std::string ElementRegistry::serializeParameters(
        std::string const & transform_name,
        std::any const & params_any) const {
    if (!params_any.has_value()) {
        return "{}";
    }

    std::type_index params_type = params_any.type();
    if (!transform_name.empty()) {
        if (auto const * elem_meta = getMetadata(transform_name)) {
            params_type = elem_meta->params_type;
        } else if (auto const * cont_meta = getContainerMetadata(transform_name)) {
            params_type = cont_meta->params_type;
        }
    }

    if (params_type == std::type_index(typeid(NoParams)) ||
        params_type == std::type_index(typeid(void))) {
        return "{}";
    }

    auto const it = param_serializers_.find(params_type);
    if (it == param_serializers_.end()) {
        return "{}";
    }
    std::string json = it->second(params_any);
    return json.empty() ? "{}" : json;
}

bool ElementRegistry::validateParameters(
        std::string const & transform_name,
        std::any const & params_any) const {
    // Get metadata to find parameter type - check both element and container transforms
    std::type_index params_type = typeid(void);

    auto const * element_metadata = getMetadata(transform_name);
    if (element_metadata) {
        params_type = element_metadata->params_type;
    } else {
        auto const * container_metadata = getContainerMetadata(transform_name);
        if (container_metadata) {
            params_type = container_metadata->params_type;
        } else {
            return false;// Transform not found in either registry
        }
    }

    // Look up validator for this parameter type
    auto it = param_validators_.find(params_type);
    if (it == param_validators_.end()) {
        return false;// No validator registered
    }

    // Validate
    return it->second(params_any);
}

}// namespace Neuralyzer::Transforms::V2
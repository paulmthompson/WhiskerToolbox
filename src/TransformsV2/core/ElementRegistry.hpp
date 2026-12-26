/**
 * @file ElementRegistry.hpp
 * @brief Runtime and compile-time typed registry for element, time-grouped, and container transforms
 *
 * Indexes pure transform callables, parameter schemas, JSON serializers/deserializers, and
 * pre-bound `IParamExecutor` / `ITimeGroupedParamExecutor` factories by `(input_type, name)` and
 * `TypeTriple`. Pre-binding executor factories at registration time lets pipelines resolve string
 * names once at step compilation and execute hot loops without per-element hash lookups.
 *
 * @note Owns transform registration metadata and executor factory dispatch; multi-step execution
 *       and container lifecycle integration live in `TransformPipeline` and `DataManagerIntegration`.
 */
#ifndef NEURALYZER_V2_ELEMENT_REGISTRY_HPP
#define NEURALYZER_V2_ELEMENT_REGISTRY_HPP

#include "ComputeContext.hpp"
#include "DataManager/utils/ContainerElementMapping.hpp"
#include "ParamDeserializationResult.hpp"
#include "ParameterSchema/ParameterSchema.hpp"// ParameterSchema
#include "ParamsValidation.hpp"
#include "PipelineError.hpp"
#include "TransformTypes/TransformTypes.hpp"// ElementVariant, TransformLineageType, BatchVariant
#include "detail/ContainerExecutor.hpp"     // for IContainerExecutor
#include "detail/ParamExecutor.hpp"         // IParamExecutor, TypedParamExecutor, ITimeGroupedParamExecutor, TypedTimeGroupedParamExecutor
#include "extension/ContainerRegistry.hpp"  // ContainerTransformMetadata
#include "extension/ElementTransform.hpp"   // TypedTimeGroupedTransform, TypedTransform, is_tuple_v

#include "DataManagerTypes.hpp"

#include "Observer/Observer_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <any>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>


namespace Neuralyzer::Transforms::V2 {

struct TimeSeriesOps;

// ============================================================================
// Empty parameter type for stateless transforms
// ============================================================================

/**
 * @brief Empty parameter struct for transforms that don't need configuration
 */
struct NoParams {};


// ============================================================================
// Transform Metadata
// ============================================================================

/**
 * @brief Metadata about a registered transform
 */
struct TransformMetadata {
    std::string name;
    std::string description;
    std::string category;// "Image Processing", "Geometry", "Statistics", etc.

    std::type_index input_type = typeid(void);
    std::type_index output_type = typeid(void);
    std::type_index params_type = typeid(void);

    bool is_multi_input = false;
    size_t input_arity = 1;
    std::vector<std::type_index> individual_input_types;// For multi-input

    bool is_time_grouped = false;       // True if this operates on span<Element> per time
    bool produces_single_output = false;// True if time-grouped transform produces exactly 1 output per time point

    // Lineage tracking - describes the entity relationship between input and output
    TransformLineageType lineage_type = TransformLineageType::None;

    // For UI generation
    std::string input_type_name;
    std::string output_type_name;
    std::string params_type_name;
    std::function<void(ParameterSchema &)> annotate_schema;

    // Version and authorship
    std::string version = "1.0";
    std::string author;

    // Performance hints
    bool is_expensive = false;// Hint for parallelization
    bool is_deterministic = true;
    bool supports_cancellation = false;
};

// ============================================================================
// Element Registry
// ============================================================================

/**
 * @brief Registry for element-level transforms
 * 
 * Maintains a compile-time typed registry of transforms that operate on
 * individual elements (Mask2D, Line2D, float, etc.).
 * 
 * Features:
 * - Type-safe registration and lookup
 * - Query by input/output types
 * - Automatic container lifting
 * - Metadata for UI generation
 */
class ElementRegistry {
public:
    ElementRegistry() = default;

    // Make registry non-copyable (singleton-like usage)
    ElementRegistry(ElementRegistry const &) = delete;
    ElementRegistry & operator=(ElementRegistry const &) = delete;
    ElementRegistry(ElementRegistry &&) = default;
    ElementRegistry & operator=(ElementRegistry &&) = default;

    /**
     * @brief Get global singleton instance
     * 
     * @return Reference to the global registry
     */
    static ElementRegistry & instance() {
        static ElementRegistry registry;
        return registry;
    }

    // ========================================================================
    // Single-Input Transform Registration
    // ========================================================================

    /**
     * @brief Register single-input element transform with parameters
     * 
     * @tparam In Input element type (e.g., Mask2D)
     * @tparam Out Output element type (e.g., float)
     * @tparam Params Parameter type (must be default constructible)
     * 
     * @param name Unique transform name
     * @param func Transform function
     * @param metadata Optional metadata for UI
     */
    template<typename In, typename Out, typename Params>
    void registerTransform(
            std::string const & name,
            std::function<Out(In const &, Params const &)> func,
            TransformMetadata metadata = {});

    /**
     * @brief Register single-input context-aware element transform.
     *
     * Defined in ElementRegistryRegistration.hpp.
     */
    template<typename In, typename Out, typename Params>
    void registerContextTransform(
            std::string const & name,
            std::function<Out(In const &, Params const &, ComputeContext const &)> func,
            TransformMetadata metadata = {});

    /**
     * @brief Register stateless transform (no parameters)
     *
     * Defined in ElementRegistryRegistration.hpp.
     */
    template<typename In, typename Out>
    void registerTransform(
            std::string const & name,
            std::function<Out(In const &)> func,
            TransformMetadata metadata = {});

    // ========================================================================
    // Time-Grouped Transform Registration (M→N per time)
    // ========================================================================

    /**
     * @brief Register time-grouped transform
     * 
     * For transforms that operate on all elements at a single time point.
     * Signature: (span<In>, Params) → vector<Out>
     * 
     * @tparam In Input element type (e.g., float)
     * @tparam Out Output element type (e.g., float)
     * @tparam Params Parameter type
     * 
     * Defined in ElementRegistryRegistration.hpp.
     */
    template<typename In, typename Out, typename Params>
    void registerTimeGroupedTransform(
            std::string const & name,
            std::function<std::vector<Out>(std::span<In const>, Params const &)> func,
            TransformMetadata metadata = {});

    /**
     * @brief Register stateless time-grouped transform (no parameters)
     *
     * Defined in ElementRegistryRegistration.hpp.
     */
    template<typename In, typename Out>
    void registerTimeGroupedTransform(
            std::string const & name,
            std::function<std::vector<Out>(std::span<In const>)> func,
            TransformMetadata metadata = {});

    // ========================================================================
    // Multi-Input Transform Registration
    // ========================================================================

    /**
     * @brief Register binary element transform
     * 
     * Wraps binary function as tuple-input function for consistency.
     * Defined in ElementRegistryRegistration.hpp.
     */
    template<typename In1, typename In2, typename Out, typename Params>
    void registerBinaryTransform(
            std::string const & name,
            std::function<Out(In1 const &, In2 const &, Params const &)> func,
            TransformMetadata metadata = {});

    // ========================================================================
    // Transform Execution
    // ========================================================================

    /**
     * @brief Execute single-input transform without throwing on lookup/type mismatch.
     */
    template<typename In, typename Out, typename Params>
    [[nodiscard]] std::expected<Out, PipelineError> execute(
            std::string const & name,
            In const & input,
            Params const & params,
            ComputeContext const & ctx = {}) const {

        auto transform = getTransform<In, Out, Params>(name);
        if (!transform) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnknownTransform,
                    .operation_name = name,
                    .message = "Transform not found: " + name});
        }

        return transform->execute(input, params, ctx);
    }

    /**
     * @brief Execute binary transform without throwing on lookup/type mismatch.
     */
    template<typename In1, typename In2, typename Out, typename Params>
    [[nodiscard]] std::expected<Out, PipelineError> executeBinary(
            std::string const & name,
            In1 const & input1,
            In2 const & input2,
            Params const & params,
            ComputeContext const & ctx = {}) const {

        using TupleIn = std::tuple<In1, In2>;
        auto transform = getTransform<TupleIn, Out, Params>(name);
        if (!transform) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnknownTransform,
                    .operation_name = name,
                    .message = "Transform not found: " + name});
        }

        auto inputs = std::tie(input1, input2);
        return transform->execute(inputs, params, ctx);
    }

    /**
     * @brief Execute time-grouped transform without throwing on lookup/type mismatch.
     */
    template<typename In, typename Out, typename Params>
    [[nodiscard]] std::expected<std::vector<Out>, PipelineError> executeTimeGrouped(
            std::string const & name,
            std::span<In const> inputs,
            Params const & params) const {

        auto transform = getTimeGroupedTransform<In, Out, Params>(name);
        if (!transform) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnknownTransform,
                    .operation_name = name,
                    .message = "Time-grouped transform not found: " + name});
        }

        return transform->execute(inputs, params);
    }

    // ========================================================================
    // Container Transform Registration and Execution
    // ========================================================================

    /**
     * @brief Register a container-level transform
     * 
     * These are transforms that need full container access (temporal dependencies, etc.)
     * Transform function should be pure: take concrete types, return concrete types.
     * No virtual inheritance, no variants - pipeline handles type erasure.
     * 
     * @tparam InContainer Input container type (e.g., AnalogTimeSeries)
     * @tparam OutContainer Output container type (e.g., DigitalEventSeries)  
     * @tparam Params Parameter type
     * 
     * @param name Unique transform name
     * @param func Transform function: (Container const&, Params const&, Context const&) -> shared_ptr<Container>
     * @param metadata Optional metadata
     */
    template<typename InContainer, typename OutContainer, typename Params>
    void registerContainerTransform(
            std::string const & name,
            std::function<std::shared_ptr<OutContainer>(
                    InContainer const &,
                    Params const &,
                    ComputeContext const &)>
                    func,
            ContainerTransformMetadata metadata = {});

    /**
     * @brief Execute a container transform
     * 
     * @tparam InContainer Input container type
     * @tparam OutContainer Output container type
     * @tparam Params Parameter type
     * 
     * @param name Transform name
     * @param input Input container (concrete type, not variant)
     * @param params Parameters (concrete type, not type-erased)
     * @param ctx Compute context for progress/cancellation
     * @return Shared pointer to output container, or `nullptr` if transform not found or cancelled
     */
    template<typename InContainer, typename OutContainer, typename Params>
    std::shared_ptr<OutContainer> executeContainerTransform(
            std::string const & name,
            InContainer const & input,
            Params const & params,
            ComputeContext const & ctx = {}) const {

        auto transform = getContainerTransform<InContainer, OutContainer, Params>(name);
        if (!transform) {
            return nullptr;
        }

        auto result = transform->execute(input, params, ctx);

        // Pipeline/registry handles TimeFrame propagation when the transform did not set one
        if (result && !result->getTimeFrame() && input.getTimeFrame()) {
            result->setTimeFrame(input.getTimeFrame());
        }

        return result;
    }

    /**
     * @brief Check if a transform is a container transform
     */
    bool isContainerTransform(std::string const & name) const;

    /**
     * @brief Get container transform metadata
     */
    ContainerTransformMetadata const * getContainerMetadata(std::string const & name) const;

    /**
     * @brief Get all container transforms for an input type
     */
    std::vector<std::string> getContainerTransformsForInputType(std::type_index input_type) const;

    /**
     * @brief Create a container executor from parameters
     * 
     * Uses the registered factory to create a typed executor with captured parameters.
     * Returns the IContainerExecutor interface for type-erased execution.
     * 
     * @param name Transform name
     * @param params_any Type-erased parameters (must match registered type)
     * @return Shared pointer to IContainerExecutor, or nullptr if not found
     */
    std::shared_ptr<IContainerExecutor> createContainerExecutor(
            std::string const & name,
            std::any const & params_any) const;

    /**
     * @brief Execute container transform with dynamic parameter dispatch
     *
     * @param name Transform name
     * @param input_variant Input data as DataTypeVariant
     * @param params_any Type-erased parameters
     * @param ctx Compute context
     * @return Output data as DataTypeVariant, or `PipelineError` on lookup, type, cancellation, or null output
     */
    [[nodiscard]] std::expected<DataTypeVariant, PipelineError> executeContainerTransformDynamic(
            std::string const & name,
            DataTypeVariant const & input_variant,
            std::any const & params_any,
            ComputeContext const & ctx = {}) const;

    /**
     * @brief Register binary container transform
     * 
     * For container-level transforms that need two full containers as input
     * and handle their own time alignment and ragged structure.
     * 
     * Example: AnalogIntervalPeak(DigitalIntervalSeries, AnalogTimeSeries) → DigitalEventSeries
     * 
     * @tparam InContainer1 First input container type
     * @tparam InContainer2 Second input container type
     * @tparam OutContainer Output container type
     * @tparam Params Parameter type
     */
    template<typename InContainer1, typename InContainer2, typename OutContainer, typename Params>
    void registerBinaryContainerTransform(
            std::string const & name,
            std::function<std::shared_ptr<OutContainer>(
                    InContainer1 const &,
                    InContainer2 const &,
                    Params const &,
                    ComputeContext const &)>
                    func,
            ContainerTransformMetadata metadata = {});

    /**
     * @brief Execute binary container transform
     * 
     * @param name Transform name
     * @param input1 First input container
     * @param input2 Second input container
     * @param params Parameters
     * @param ctx Compute context
     * @return Shared pointer to output container, or `nullptr` if transform not found
     */
    template<typename InContainer1, typename InContainer2, typename OutContainer, typename Params>
    std::shared_ptr<OutContainer> executeBinaryContainerTransform(
            std::string const & name,
            InContainer1 & input1,
            InContainer2 & input2,
            Params const & params,
            ComputeContext const & ctx = {}) const {

        using TupleIn = std::tuple<InContainer1 &, InContainer2 &>;
        auto transform = getContainerTransform<TupleIn, OutContainer, Params>(name);
        if (!transform) {
            return nullptr;
        }

        // Create tuple of references (no copying!)
        auto const inputs = std::tie(input1, input2);
        auto result = transform->execute(inputs, params, ctx);

        // Propagate TimeFrame from first input when the transform did not set one
        if (result && !result->getTimeFrame() && input1.getTimeFrame()) {
            result->setTimeFrame(input1.getTimeFrame());
        }

        return result;
    }

    // ========================================================================
    // Container-Level Execution (Automatic Lifting)
    // ========================================================================

    /**
     * @brief Get a callable transform function from the registry
     * 
     * Returns a lambda that captures the transform and parameters,
     * allowing it to be used with standard algorithms or materializers.
     * 
     * @tparam In Input element type
     * @tparam Out Output element type
     * @tparam Params Parameter type
     * 
     * @param name Transform name
     * @param params Parameters to bind to the transform
     * @return Bound callable applying the transform, or `PipelineError` (`UnknownTransform`) if not found
     */
    template<typename In, typename Out, typename Params>
    [[nodiscard]] std::expected<std::function<Out(In const &)>, PipelineError>
    getTransformFunction(std::string const & name, Params const & params) const {
        auto transform = getTransform<In, Out, Params>(name);
        if (!transform) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnknownTransform,
                    .operation_name = name,
                    .message = "Transform not found: " + name});
        }

        return std::function<Out(In const &)>(
                [transform, params](In const & input) -> Out {
                    return transform->execute(input, params, ComputeContext{});
                });
    }

    // ========================================================================
    // Query Interface
    // ========================================================================

    /**
     * @brief Get all transform names applicable to an input type
     */
    std::vector<std::string> getTransformsForInputType(std::type_index input_type) const;

    /**
     * @brief Get all transform names that produce an output type
     */
    std::vector<std::string> getTransformsForOutputType(std::type_index output_type) const;

    /**
     * @brief Get all transform names that take In and produce Out
     */
    template<typename In, typename Out>
    std::vector<std::string> getCompatibleTransforms() const {
        std::vector<std::string> result;

        auto input_transforms = getTransformsForInputType(typeid(In));

        for (auto const & name: input_transforms) {
            auto const & meta = metadata_.at(name);
            if (meta.output_type == typeid(Out)) {
                result.push_back(name);
            }
        }

        return result;
    }

    /**
     * @brief Get metadata for a transform
     */
    TransformMetadata const * getMetadata(std::string const & name) const;

    // ========================================================================
    // Parameter Schema Query
    // ========================================================================

    /**
     * @brief Get the parameter schema for a transform by name
     *
     * Returns the ParameterSchema describing all fields and their types,
     * constraints, and UI hints for the transform's parameter struct.
     *
     * @param transform_name Name of the transform
     * @return Pointer to ParameterSchema, or nullptr if not found
     */
    ParameterSchema const * getParameterSchema(std::string const & transform_name) const;

    /**
     * @brief Get the parameter schema for a params type_index directly
     */
    ParameterSchema const * getParameterSchemaByType(std::type_index params_type) const;

    /**
     * @brief Check if transform exists (element or container)
     */
    bool hasTransform(std::string const & name) const;

    /**
     * @brief Check if an element-level transform exists (not container)
     */
    bool hasElementTransform(std::string const & name) const;

    /**
     * @brief Get all registered transform names
     */
    std::vector<std::string> getAllTransformNames() const;

    /**
     * @brief Get all registered container-level transform names
     */
    [[nodiscard]] std::vector<std::string> getAllContainerTransformNames() const;

    /**
     * @brief Return true if @p name is a multi-input (binary/n-ary) element or container transform.
     */
    [[nodiscard]] bool isMultiInputTransform(std::string const & name) const;

    /**
     * @brief Return true if @p name is marked `is_expensive` in element or container metadata.
     */
    [[nodiscard]] bool isExpensiveTransform(std::string const & name) const;

    /**
     * @brief Return sorted, duplicate-free transform names (container + lifted element) compatible
     *        with @p container_type.
     *
     * @param container_type `std::type_index` of the input container (e.g. `typeid(AnalogTimeSeries)`).
     * @param include_multi_input When false, excludes binary/n-ary transforms.
     */
    [[nodiscard]] std::vector<std::string> getCompatibleTransformsForContainer(
            std::type_index container_type,
            bool include_multi_input = true) const;

    /**
     * @brief Register JSON parameter deserializer for a parameter type
     * 
     * This allows the registry to deserialize JSON strings into typed parameters
     * without needing a variant or manual dispatch.
     * 
     * @tparam Params Parameter type
     * @param deserializer Function that converts JSON string to std::any containing Params
     */
    template<typename Params>
    void registerParamDeserializer(
            std::function<std::any(std::string const &)> deserializer) {
        param_deserializers_[typeid(Params)] = std::move(deserializer);
    }

    /**
     * @brief Deserialize JSON parameters for a transform by name
     * 
     * Looks up the transform's parameter type and uses the registered deserializer.
     * 
     * @param transform_name Name of the transform
     * @param json_str JSON string containing parameters
     * @return std::any containing typed parameters, or empty std::any on failure
     */
    std::any deserializeParameters(
            std::string const & transform_name,
            std::string const & json_str) const;

    /**
     * @brief Deserialize and validate JSON parameters for a transform, preserving error diagnostics.
     *
     * Preserves field-level rfl::Error messages (type mismatches, rfl::Validator failures) and
     * parameter_schema::detail::validateFields() messages instead of discarding them.
     *
     * @param transform_name Name of the transform (element or container)
     * @param json_str JSON string containing parameters
     * @return ParamDeserializationResult containing typed parameters or a descriptive error string
     */
    [[nodiscard]] ParamDeserializationResult deserializeParametersWithError(
            std::string const & transform_name,
            std::string const & json_str) const;

    /**
     * @brief Validate JSON parameters for a transform without constructing an executor.
     *
     * @param transform_name Name of the transform (element or container)
     * @param json_str JSON string containing parameters
     * @return std::nullopt if valid, or a descriptive error string on failure
     */
    [[nodiscard]] std::optional<std::string> validateParametersJson(
            std::string const & transform_name,
            std::string const & json_str) const;

    /**
     * @brief Serialize type-erased parameters for a transform into canonical JSON.
     *
     * Returns `"{}"` when @p params_any is empty, holds `NoParams`, or has no custom fields.
     */
    [[nodiscard]] std::string serializeParameters(
            std::string const & transform_name,
            std::any const & params_any) const;

    /**
     * @brief Validate that parameters match the expected type for a transform
     * 
     * This checks that the std::any contains parameters of the correct type
     * for the given transform, based on registered metadata.
     * 
     * @param transform_name Name of the transform
     * @param params_any Type-erased parameters to validate
     * @return true if parameters are valid for this transform
     */
    bool validateParameters(
            std::string const & transform_name,
            std::any const & params_any) const;

    // ========================================================================
    // Typed Parameter Executors (eliminates per-element dispatch)
    // ========================================================================

    /**
     * @brief Register a typed executor factory for a specific type signature
     * 
     * The factory creates executors with parameters already captured,
     * eliminating per-element parameter casts and type dispatch.
     * 
     * @tparam In Input element type
     * @tparam Out Output element type
     * @tparam Params Parameter type
     * @param factory Function that creates executor from type-erased params
     */
    template<typename In, typename Out, typename Params>
    void registerTypedExecutorFactory(
            std::function<std::unique_ptr<IParamExecutor>(std::any const &)> factory) {
        TypeTriple key{typeid(In), typeid(Out), typeid(Params)};
        custom_typed_executor_factories_[key] = factory;
        typed_executor_factories_[key] = std::move(factory);
    }

    /**
     * @brief Register a typed time-grouped executor factory
     */
    template<typename In, typename Out, typename Params>
    void registerTimeGroupedExecutorFactory(
            std::function<std::unique_ptr<ITimeGroupedParamExecutor>(std::any const &)> factory) {
        TypeTriple key{typeid(In), typeid(Out), typeid(Params)};
        custom_time_grouped_executor_factories_[key] = factory;
        time_grouped_executor_factories_[key] = std::move(factory);
    }

    /**
     * @brief Create a typed executor bound directly to @p transform_name (zero per-element lookups).
     */
    [[nodiscard]] std::expected<std::unique_ptr<IParamExecutor>, PipelineError> createTypedExecutor(
            std::string const & transform_name,
            TypeTriple const & key,
            std::any const & params) const {
        if (auto custom_it = custom_typed_executor_factories_.find(key);
            custom_it != custom_typed_executor_factories_.end()) {
            auto exec = custom_it->second(params);
            if (!exec) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::ParameterParseError,
                        .operation_name = transform_name,
                        .message = "Parameter std::any type mismatch for transform: " + transform_name});
            }
            return exec;
        }
        if (auto named_it = named_typed_executor_factories_.find(std::make_pair(key, transform_name));
            named_it != named_typed_executor_factories_.end()) {
            auto exec = named_it->second(params);
            if (!exec) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::ParameterParseError,
                        .operation_name = transform_name,
                        .message = "Parameter std::any type mismatch for transform: " + transform_name});
            }
            return exec;
        }
        auto fallback = createTypedExecutor(key, params);
        if (!fallback.has_value() && fallback.error().operation_name.empty()) {
            fallback.error().operation_name = transform_name;
        }
        return fallback;
    }

    /**
     * @brief Create a typed executor for given parameters (type-triple fallback).
     */
    [[nodiscard]] std::expected<std::unique_ptr<IParamExecutor>, PipelineError> createTypedExecutor(
            TypeTriple const & key,
            std::any const & params) const {
        if (auto custom_it = custom_typed_executor_factories_.find(key);
            custom_it != custom_typed_executor_factories_.end()) {
            auto exec = custom_it->second(params);
            if (!exec) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::ParameterParseError,
                        .message = "Parameter std::any type mismatch for custom typed executor"});
            }
            return exec;
        }
        auto factory_it = typed_executor_factories_.find(key);
        if (factory_it == typed_executor_factories_.end()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::InputTypeMismatch,
                    .message = "No typed executor factory registered for type triple: " +
                               std::string(key.input_type.name()) + " -> " +
                               std::string(key.output_type.name()) + " (" +
                               std::string(key.params_type.name()) + ")"});
        }

        auto exec = factory_it->second(params);
        if (!exec) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterParseError,
                    .message = "Parameter std::any type mismatch for typed executor: " +
                               std::string(key.params_type.name())});
        }
        return exec;
    }

    /**
     * @brief Create a typed time-grouped executor bound directly to @p transform_name.
     */
    [[nodiscard]] std::expected<std::unique_ptr<ITimeGroupedParamExecutor>, PipelineError>
    createTimeGroupedExecutor(
            std::string const & transform_name,
            TypeTriple const & key,
            std::any const & params) const {
        if (auto custom_it = custom_time_grouped_executor_factories_.find(key);
            custom_it != custom_time_grouped_executor_factories_.end()) {
            auto exec = custom_it->second(params);
            if (!exec) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::ParameterParseError,
                        .operation_name = transform_name,
                        .message = "Parameter std::any type mismatch for time-grouped transform: " + transform_name});
            }
            return exec;
        }
        if (auto named_it = named_time_grouped_executor_factories_.find(std::make_pair(key, transform_name));
            named_it != named_time_grouped_executor_factories_.end()) {
            auto exec = named_it->second(params);
            if (!exec) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::ParameterParseError,
                        .operation_name = transform_name,
                        .message = "Parameter std::any type mismatch for time-grouped transform: " + transform_name});
            }
            return exec;
        }
        auto fallback = createTimeGroupedExecutor(key, params);
        if (!fallback.has_value() && fallback.error().operation_name.empty()) {
            fallback.error().operation_name = transform_name;
        }
        return fallback;
    }

    /**
     * @brief Create a typed time-grouped executor for given parameters (type-triple fallback).
     */
    [[nodiscard]] std::expected<std::unique_ptr<ITimeGroupedParamExecutor>, PipelineError>
    createTimeGroupedExecutor(
            TypeTriple const & key,
            std::any const & params) const {
        if (auto custom_it = custom_time_grouped_executor_factories_.find(key);
            custom_it != custom_time_grouped_executor_factories_.end()) {
            auto exec = custom_it->second(params);
            if (!exec) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::ParameterParseError,
                        .message = "Parameter std::any type mismatch for custom time-grouped executor"});
            }
            return exec;
        }
        auto factory_it = time_grouped_executor_factories_.find(key);
        if (factory_it == time_grouped_executor_factories_.end()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::InputTypeMismatch,
                    .message = "No typed time-grouped executor factory registered for type triple: " +
                               std::string(key.input_type.name()) + " -> " +
                               std::string(key.output_type.name()) + " (" +
                               std::string(key.params_type.name()) + ")"});
        }

        auto exec = factory_it->second(params);
        if (!exec) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterParseError,
                    .message = "Parameter std::any type mismatch for time-grouped executor: " +
                               std::string(key.params_type.name())});
        }
        return exec;
    }

    /**
     * @brief Execute transform with typed executor (zero per-element dispatch)
     */
    [[nodiscard]] std::expected<ElementVariant, PipelineError> executeWithDynamicParams(
            std::string const & transform_name,
            ElementVariant const & input_element,
            std::any const & params,
            std::type_index in_type,
            std::type_index out_type,
            std::type_index param_type) const {
        TypeTriple key{in_type, out_type, param_type};

        auto executor = createTypedExecutor(transform_name, key, params);
        if (!executor.has_value()) {
            return std::unexpected(std::move(executor.error()));
        }

        return (*executor)->execute(transform_name, input_element);
    }

    /**
     * @brief Execute transform with dynamic parameters and arbitrary input type
     */
    [[nodiscard]] std::expected<ElementVariant, PipelineError> executeWithDynamicParamsAny(
            std::string const & transform_name,
            std::any const & input_element,
            std::any const & params,
            std::type_index in_type,
            std::type_index out_type,
            std::type_index param_type) const {
        TypeTriple key{in_type, out_type, param_type};

        auto executor = createTypedExecutor(transform_name, key, params);
        if (!executor.has_value()) {
            return std::unexpected(std::move(executor.error()));
        }

        return (*executor)->executeAny(transform_name, input_element);
    }

    /**
     * @brief Execute time-grouped transform with typed executor
     */
    [[nodiscard]] std::expected<BatchVariant, PipelineError> executeTimeGroupedWithDynamicParams(
            std::string const & transform_name,
            BatchVariant const & input_span,
            std::any const & params,
            std::type_index in_type,
            std::type_index out_type,
            std::type_index param_type) const {
        TypeTriple key{in_type, out_type, param_type};

        auto executor = createTimeGroupedExecutor(transform_name, key, params);
        if (!executor.has_value()) {
            return std::unexpected(std::move(executor.error()));
        }

        return (*executor)->execute(transform_name, input_span);
    }

    /**
     * @brief Look up a registered typed element transform by name.
     *
     * @return Read-only handle to the typed transform, or `nullptr` if not registered
     */
    template<typename In, typename Out, typename Params>
    [[nodiscard]] std::shared_ptr<TypedTransform<In, Out, Params> const>
    getTransform(std::string const & name) const {
        auto key = std::make_pair(std::type_index(typeid(In)), name);
        auto it = transforms_.find(key);

        if (it == transforms_.end()) {
            return nullptr;
        }

        return std::static_pointer_cast<TypedTransform<In, Out, Params> const>(it->second);
    }

    /**
     * @brief Look up a registered typed time-grouped transform by name.
     *
     * @return Read-only handle to the typed time-grouped transform, or `nullptr` if not registered
     */
    template<typename In, typename Out, typename Params>
    [[nodiscard]] std::shared_ptr<TypedTimeGroupedTransform<In, Out, Params> const>
    getTimeGroupedTransform(std::string const & name) const {
        auto key = std::make_pair(std::type_index(typeid(In)), name);
        auto it = time_grouped_transforms_.find(key);

        if (it == time_grouped_transforms_.end()) {
            return nullptr;
        }

        return std::static_pointer_cast<TypedTimeGroupedTransform<In, Out, Params> const>(it->second);
    }

    /**
     * @brief Look up a registered typed container transform by name.
     *
     * @return Read-only handle to the typed container transform, or `nullptr` if not registered
     */
    template<typename InContainer, typename OutContainer, typename Params>
    [[nodiscard]] std::shared_ptr<TypedContainerTransform<InContainer, OutContainer, Params> const>
    getContainerTransform(std::string const & name) const {
        auto key = std::make_pair(std::type_index(typeid(InContainer)), name);
        auto it = container_transforms_.find(key);
        if (it == container_transforms_.end()) {
            return nullptr;
        }
        return std::static_pointer_cast<TypedContainerTransform<InContainer, OutContainer, Params> const>(
                it->second);
    }

private:
    /**
     * @brief Auto-register all parameter-related factories for a parameter type
     * 
     * This is called automatically during transform registration and sets up:
     * 1. JSON deserializer (using reflect-cpp)
     * 2. Parameter validator
     * 3. Typed executor factory (for pipeline execution)
     * 4. PipelineStep factory (for pipeline loading from JSON)
     * 
     * @tparam In Input element type
     * @tparam Out Output element type
     * @tparam Params Parameter type (must be reflect-cpp serializable)
     */
    template<typename In, typename Out, typename Params>
    void registerParamDeserializerIfNeeded(
            std::function<void(ParameterSchema &)> annotate_schema = {});

    /**
     * @brief Register parameter handling for container transforms
     */
    template<typename InContainer, typename OutContainer, typename Params>
    void registerContainerParamHandling(
            std::function<void(ParameterSchema &)> annotate_schema = {});

    // Hash function for pair<type_index, string>
    struct PairHash {
        template<typename T1, typename T2>
        std::size_t operator()(std::pair<T1, T2> const & p) const {
            auto h1 = std::hash<T1>{}(p.first);
            auto h2 = std::hash<T2>{}(p.second);
            return h1 ^ (h2 << 1);
        }

        // Specialized hash for pair<TypeTriple, std::type_index>
        std::size_t operator()(std::pair<TypeTriple, std::type_index> const & p) const {
            TypeTripleHash triple_hash;
            auto h1 = triple_hash(p.first);
            auto h2 = std::hash<std::type_index>{}(p.second);
            return h1 ^ (h2 << 1);
        }

        // Specialized hash for pair<TypeTriple, std::string>
        std::size_t operator()(std::pair<TypeTriple, std::string> const & p) const {
            TypeTripleHash triple_hash;
            auto h1 = triple_hash(p.first);
            auto h2 = std::hash<std::string>{}(p.second);
            return h1 ^ (h2 << 1);
        }
    };

    // Storage
    std::unordered_map<
            std::pair<std::type_index, std::string>,
            std::shared_ptr<void>,
            PairHash>
            transforms_;

    std::unordered_map<
            std::pair<std::type_index, std::string>,
            std::shared_ptr<void>,
            PairHash>
            time_grouped_transforms_;

    std::unordered_map<std::string, TransformMetadata> metadata_;

    std::unordered_map<std::type_index, std::vector<std::string>> input_type_to_names_;
    std::unordered_map<std::type_index, std::vector<std::string>> output_type_to_names_;

    // Typed executor factories (create executors with captured parameters)
    std::unordered_map<
            TypeTriple,
            std::function<std::unique_ptr<IParamExecutor>(std::any const &)>,
            TypeTripleHash>
            typed_executor_factories_;

    std::unordered_map<
            TypeTriple,
            std::function<std::unique_ptr<IParamExecutor>(std::any const &)>,
            TypeTripleHash>
            custom_typed_executor_factories_;

    std::unordered_map<
            std::pair<TypeTriple, std::string>,
            std::function<std::unique_ptr<IParamExecutor>(std::any const &)>,
            PairHash>
            named_typed_executor_factories_;

    std::unordered_map<
            TypeTriple,
            std::function<std::unique_ptr<ITimeGroupedParamExecutor>(std::any const &)>,
            TypeTripleHash>
            time_grouped_executor_factories_;

    std::unordered_map<
            TypeTriple,
            std::function<std::unique_ptr<ITimeGroupedParamExecutor>(std::any const &)>,
            TypeTripleHash>
            custom_time_grouped_executor_factories_;

    std::unordered_map<
            std::pair<TypeTriple, std::string>,
            std::function<std::unique_ptr<ITimeGroupedParamExecutor>(std::any const &)>,
            PairHash>
            named_time_grouped_executor_factories_;

    // Note: No executor caching - executors are created fresh for each pipeline execution
    // to avoid stale data issues with preprocessing. The per-element optimization
    // (captured params, no per-element any_cast) is still achieved.

    // JSON parameter deserializers (type_index -> JSON string -> std::any)
    std::unordered_map<
            std::type_index,
            std::function<std::any(std::string const &)>>
            param_deserializers_;

    // Diagnostic JSON parameter deserializers preserving rfl::Error / validateFields() messages
    std::unordered_map<
            std::type_index,
            std::function<ParamDeserializationResult(std::string const &)>>
            param_deserializers_with_error_;

    // Parameter type validators (type_index -> std::any validator)
    // Just validates that std::any contains the correct type
    mutable std::unordered_map<
            std::type_index,
            std::function<bool(std::any const &)>>
            param_validators_;

    // JSON parameter serializers (type_index -> std::any -> JSON string)
    std::unordered_map<
            std::type_index,
            std::function<std::string(std::any const &)>>
            param_serializers_;

    // ========================================================================
    // Parameter Schema (Auto-Generated UI Support)
    // ========================================================================

    // Schema factories (type_index -> factory that produces ParameterSchema)
    // Registered alongside deserializers during transform registration
    std::unordered_map<
            std::type_index,
            std::function<ParameterSchema()>>
            schema_factories_;

    // Cached schemas (lazily populated on first access)
    mutable std::unordered_map<std::type_index, ParameterSchema> schema_cache_;

    // ========================================================================
    // Container Transform Storage (Separate from Element Transforms)
    // ========================================================================

    // Container transforms storage
    std::unordered_map<
            std::pair<std::type_index, std::string>,
            std::shared_ptr<void>,
            PairHash>
            container_transforms_;

    std::unordered_map<std::string, ContainerTransformMetadata> container_metadata_;

    std::unordered_map<std::type_index, std::vector<std::string>> container_input_to_names_;
    std::unordered_map<std::type_index, std::vector<std::string>> container_output_to_names_;

    // Container executor factories (keyed by TypeTriple)
    // Returns IContainerExecutor which provides type-erased execution
    std::unordered_map<
            TypeTriple,
            std::function<std::shared_ptr<IContainerExecutor>(std::any const &)>,
            TypeTripleHash>
            container_executor_factories_;

    // Cache of container executors
    mutable std::unordered_map<
            std::pair<TypeTriple, std::type_index>,
            std::shared_ptr<void>,
            PairHash>
            container_executor_cache_;

    // ========================================================================
    // Container Operations (Type Erasure Support)
    // ========================================================================

public:
    struct ContainerOps {
        // Get size of vector<T> wrapped in any
        std::function<size_t(std::any const &)> getSize;

        // Get element at index from vector<T> wrapped in any
        std::function<std::any(std::any const &, size_t)> getElement;

        // Build vector<T> from generator function
        std::function<std::any(size_t, std::function<std::any(size_t)>)> buildVector;

        // Convert vector<T> (in any) to span<T const> (in any)
        std::function<std::any(std::any const &)> vectorToSpan;
    };

    /**
     * @brief Register container operations for a type T
     * 
     * Enables generic pipeline execution by providing type-erased access
     * to vector<T> and span<T>.
     */
    template<typename T>
    void registerContainerOps() {
        std::type_index type_idx = typeid(T);
        if (container_ops_.find(type_idx) != container_ops_.end()) {
            return;
        }

        ContainerOps ops;

        ops.getSize = [](std::any const & vec_any) -> size_t {
            auto const * vec = std::any_cast<std::vector<T>>(&vec_any);
            return vec != nullptr ? vec->size() : 0U;
        };

        ops.getElement = [](std::any const & vec_any, size_t index) -> std::any {
            auto const * vec = std::any_cast<std::vector<T>>(&vec_any);
            if (vec == nullptr || index >= vec->size()) {
                return {};
            }
            return std::any{(*vec)[index]};
        };

        ops.buildVector = [](size_t size, std::function<std::any(size_t)> generator) -> std::any {
            std::vector<T> vec;
            vec.reserve(size);
            for (size_t i = 0; i < size; ++i) {
                std::any item = generator(i);
                auto const * typed = std::any_cast<T>(&item);
                if (typed == nullptr) {
                    return {};
                }
                vec.push_back(*typed);
            }
            return std::any{std::move(vec)};
        };

        ops.vectorToSpan = [](std::any const & vec_any) -> std::any {
            auto const * vec = std::any_cast<std::vector<T>>(&vec_any);
            if (vec == nullptr) {
                return {};
            }
            return std::any{std::span<T const>{*vec}};
        };

        container_ops_[type_idx] = std::move(ops);
    }

    /**
     * @brief Get container operations for a type, or `nullptr` if unregistered.
     */
    [[nodiscard]] ContainerOps const * getContainerOps(std::type_index type_idx) const noexcept {
        auto it = container_ops_.find(type_idx);
        return (it != container_ops_.end()) ? &it->second : nullptr;
    }

    // ========================================================================
    // Time Series Operations (Type Erasure Support)
    // ========================================================================

public:
    struct TimeSeriesOps {
        std::function<std::any(std::any const & container, TimeFrameIndex time)> getAtTime;
    };

    /**
     * @brief Register time series operations for a container type
     */
    template<typename Container>
    void registerTimeSeriesOps() {
        std::type_index type_idx = typeid(Container);
        if (time_series_ops_.find(type_idx) != time_series_ops_.end()) {
            return;
        }

        TimeSeriesOps ops;
        ops.getAtTime = [](std::any const & container_any, TimeFrameIndex time) -> std::any {
            auto const * container = std::any_cast<Container>(&container_any);
            if (container == nullptr) {
                return {};
            }
            return std::any{container->getAtTime(time)};
        };
        time_series_ops_[type_idx] = std::move(ops);
    }

    /**
     * @brief Get time series operations for a type, or `nullptr` if unregistered.
     */
    [[nodiscard]] TimeSeriesOps const * getTimeSeriesOps(std::type_index type_idx) const noexcept {
        auto it = time_series_ops_.find(type_idx);
        return (it != time_series_ops_.end()) ? &it->second : nullptr;
    }

private:
    // Container operations for type erasure
    std::unordered_map<std::type_index, ContainerOps> container_ops_;
    std::unordered_map<std::type_index, ElementRegistry::TimeSeriesOps> time_series_ops_;
};

// ============================================================================
// TypedContainerExecutor Implementation (after ElementRegistry is fully declared)
// ============================================================================

template<typename InContainer, typename OutContainer, typename Params>
TypedContainerExecutor<InContainer, OutContainer, Params>::TypedContainerExecutor(Params params)
    : params_(std::move(params)) {
    detail::normalizeParamsInPlace(params_);
}

template<typename InContainer, typename OutContainer, typename Params>
std::shared_ptr<OutContainer> TypedContainerExecutor<InContainer, OutContainer, Params>::executeTyped(
        std::string const & name,
        InContainer const & input,
        ComputeContext const & ctx) const {
    auto & registry = ElementRegistry::instance();
    return registry.executeContainerTransform<InContainer, OutContainer, Params>(
            name, input, params_, ctx);
}

template<typename InContainer, typename OutContainer, typename Params>
std::expected<DataTypeVariant, PipelineError>
TypedContainerExecutor<InContainer, OutContainer, Params>::execute(
        std::string const & name,
        DataTypeVariant const & input_variant,
        ComputeContext const & ctx) const {

    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .operation_name = name,
                .message = "Computation cancelled"});
    }

    auto const * input_ptr = std::get_if<std::shared_ptr<InContainer>>(&input_variant);
    if (!input_ptr || !(*input_ptr)) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::InputTypeMismatch,
                .operation_name = name,
                .message = "Invalid input container type for transform: " + name});
    }

    auto & registry = ElementRegistry::instance();
    if (!registry.getContainerTransform<InContainer, OutContainer, Params>(name)) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnknownTransform,
                .operation_name = name,
                .message = "Container transform not found: " + name});
    }

    auto result = executeTyped(name, **input_ptr, ctx);

    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .operation_name = name,
                .message = "Computation cancelled"});
    }

    if (!result) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::NullContainerOutput,
                .operation_name = name,
                .message = "Container transform '" + name + "' returned null (computation failed)"});
    }

    return DataTypeVariant{std::move(result)};
}

// ============================================================================
// TypedParamExecutor Implementation (after ElementRegistry is fully declared)
// ============================================================================

template<typename In, typename Out, typename Params>
TypedParamExecutor<In, Out, Params>::TypedParamExecutor(
        TypedTransform<In, Out, Params> bound_fn,
        Params params)
    : bound_fn_(std::make_shared<TypedTransform<In, Out, Params> const>(std::move(bound_fn))),
      params_(std::move(params)) {
    detail::normalizeParamsInPlace(params_);
}

template<typename In, typename Out, typename Params>
TypedParamExecutor<In, Out, Params>::TypedParamExecutor(
        std::shared_ptr<TypedTransform<In, Out, Params> const> bound_fn,
        Params params)
    : bound_fn_(std::move(bound_fn)),
      params_(std::move(params)) {
    detail::normalizeParamsInPlace(params_);
}

template<typename In, typename Out, typename Params>
TypedParamExecutor<In, Out, Params>::TypedParamExecutor(Params params)
    : params_(std::move(params)) {
    detail::normalizeParamsInPlace(params_);
}

template<typename In, typename Out, typename Params>
void TypedParamExecutor<In, Out, Params>::executeBatch(
        std::span<In const> inputs,
        std::span<Out> outputs,
        ComputeContext const & ctx) const {
    assert(inputs.size() == outputs.size());
    assert(bound_fn_ != nullptr);
    for (std::size_t i = 0U; i < inputs.size(); ++i) {
        outputs[i] = bound_fn_->execute(inputs[i], params_, ctx);
    }
}

template<typename In, typename Out, typename Params>
std::expected<ElementVariant, PipelineError>
TypedParamExecutor<In, Out, Params>::execute(
        std::string const & name,
        ElementVariant const & input_variant) const {
    if constexpr (is_in_variant_v<In, ElementVariant> && is_in_variant_v<Out, ElementVariant>) {
        if (auto const * input = std::get_if<In>(&input_variant)) {
            if (bound_fn_ != nullptr) {
                return ElementVariant{bound_fn_->execute(*input, params_)};
            }
            auto & registry = ElementRegistry::instance();
            auto result = registry.execute<In, Out, Params>(name, *input, params_);
            if (!result.has_value()) {
                return std::unexpected(std::move(result.error()));
            }
            return ElementVariant{std::move(*result)};
        }
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::InputTypeMismatch,
                .operation_name = name,
                .message = "Input variant does not hold expected type: " + std::string(typeid(In).name())});
    } else {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnsupportedOperation,
                .operation_name = name,
                .message = "Type combination not supported by ElementVariant: " +
                           std::string(typeid(In).name()) + " -> " + std::string(typeid(Out).name())});
    }
}

template<typename In, typename Out, typename Params>
std::expected<ElementVariant, PipelineError>
TypedParamExecutor<In, Out, Params>::executeAny(
        std::string const & name,
        std::any const & input_any) const {
    auto const * input = std::any_cast<In>(&input_any);
    if (input == nullptr) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::InputTypeMismatch,
                .operation_name = name,
                .message = "Input std::any does not hold expected type: " + std::string(typeid(In).name())});
    }

    if constexpr (!is_in_variant_v<Out, ElementVariant>) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::OutputTypeMismatch,
                .operation_name = name,
                .message = "Output type not supported by ElementVariant: " + std::string(typeid(Out).name())});
    } else {
        if (bound_fn_ != nullptr) {
            return ElementVariant{bound_fn_->execute(*input, params_)};
        }
        auto & registry = ElementRegistry::instance();
        auto result = registry.execute<In, Out, Params>(name, *input, params_);
        if (!result.has_value()) {
            return std::unexpected(std::move(result.error()));
        }
        return ElementVariant{std::move(*result)};
    }
}

template<typename In, typename Out, typename Params>
std::expected<void, PipelineError>
TypedParamExecutor<In, Out, Params>::executeBatchErased(
        std::string const & name,
        BatchVariant const & input_batch,
        BatchVariant & output_batch,
        ComputeContext const & ctx) const {
    using InVec = std::vector<In>;
    using OutVec = std::vector<Out>;

    if constexpr (is_in_variant_v<InVec, BatchVariant> && is_in_variant_v<OutVec, BatchVariant>) {
        auto const * in_vec = std::get_if<InVec>(&input_batch);
        if (in_vec == nullptr) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::InputTypeMismatch,
                    .operation_name = name,
                    .message = "Input batch does not hold expected type: " + std::string(typeid(InVec).name())});
        }
        auto * out_vec = std::get_if<OutVec>(&output_batch);
        if (out_vec == nullptr) {
            out_vec = &output_batch.emplace<OutVec>();
        }
        if (in_vec->empty()) {
            out_vec->clear();
            return {};
        }
        if constexpr (std::is_default_constructible_v<Out>) {
            out_vec->resize(in_vec->size());
            if (bound_fn_ != nullptr) {
                executeBatch(std::span<In const>(*in_vec), std::span<Out>(*out_vec), ctx);
                return {};
            }
            auto const & registry = ElementRegistry::instance();
            auto transform = registry.getTransform<In, Out, Params>(name);
            if (!transform) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::UnknownTransform,
                        .operation_name = name,
                        .message = "Transform not found: " + name});
            }
            for (std::size_t i = 0U; i < in_vec->size(); ++i) {
                (*out_vec)[i] = transform->execute((*in_vec)[i], params_, ctx);
            }
            return {};
        } else {
            out_vec->clear();
            out_vec->reserve(in_vec->size());
            if (bound_fn_ != nullptr) {
                for (std::size_t i = 0U; i < in_vec->size(); ++i) {
                    out_vec->push_back(bound_fn_->execute((*in_vec)[i], params_, ctx));
                }
                return {};
            }
            auto const & registry = ElementRegistry::instance();
            auto transform = registry.getTransform<In, Out, Params>(name);
            if (!transform) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::UnknownTransform,
                        .operation_name = name,
                        .message = "Transform not found: " + name});
            }
            for (std::size_t i = 0U; i < in_vec->size(); ++i) {
                out_vec->push_back(transform->execute((*in_vec)[i], params_, ctx));
            }
            return {};
        }
    } else {
        return IParamExecutor::executeBatchErased(name, input_batch, output_batch, ctx);
    }
}

template<typename In, typename Out, typename Params>
TypedTimeGroupedParamExecutor<In, Out, Params>::TypedTimeGroupedParamExecutor(
        std::shared_ptr<TypedTimeGroupedTransform<In, Out, Params> const> bound_fn,
        Params params)
    : bound_fn_(std::move(bound_fn)),
      params_(std::move(params)) {
    detail::normalizeParamsInPlace(params_);
}

template<typename In, typename Out, typename Params>
TypedTimeGroupedParamExecutor<In, Out, Params>::TypedTimeGroupedParamExecutor(Params params)
    : params_(std::move(params)) {
    detail::normalizeParamsInPlace(params_);
}

template<typename In, typename Out, typename Params>
std::expected<BatchVariant, PipelineError>
TypedTimeGroupedParamExecutor<In, Out, Params>::execute(
        std::string const & name,
        BatchVariant const & input_batch) const {

    using InVec = std::vector<In>;
    using OutVec = std::vector<Out>;

    if constexpr (is_in_variant_v<InVec, BatchVariant> && is_in_variant_v<OutVec, BatchVariant>) {
        if (auto const * input_vec = std::get_if<InVec>(&input_batch)) {
            std::span<In const> const input_span(*input_vec);
            if (bound_fn_ != nullptr) {
                return BatchVariant{bound_fn_->execute(input_span, params_)};
            }
            auto & registry = ElementRegistry::instance();
            auto result = registry.executeTimeGrouped<In, Out, Params>(name, input_span, params_);
            if (!result.has_value()) {
                return std::unexpected(std::move(result.error()));
            }
            return BatchVariant{std::move(*result)};
        }
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::InputTypeMismatch,
                .operation_name = name,
                .message = "Input batch does not hold expected type: " + std::string(typeid(InVec).name())});
    } else {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnsupportedOperation,
                .operation_name = name,
                .message = "Type combination not supported by BatchVariant: " +
                           std::string(typeid(InVec).name()) + " -> " + std::string(typeid(OutVec).name())});
    }
}

// ============================================================================
// Helper: Auto-register typed executor factory during transform registration
// ============================================================================

/**
 * @brief Automatically register typed executor factory when registering transform
 * 
 * This helper ensures that every registered transform automatically gets
 * a typed executor factory, eliminating manual registration boilerplate.
 */
template<typename In, typename Out, typename Params>
struct AutoRegisterTypedExecutor {
    AutoRegisterTypedExecutor() {
        auto & registry = ElementRegistry::instance();

        registry.registerTypedExecutorFactory<In, Out, Params>(
                [](std::any const & params_any) -> std::unique_ptr<IParamExecutor> {
                    auto const * params = std::any_cast<Params>(&params_any);
                    if (params == nullptr ||
                        detail::checkStructParamsValidation(*params).has_value()) {
                        return nullptr;
                    }
                    return std::make_unique<TypedParamExecutor<In, Out, Params>>(*params);
                });
    }
};

// Invoke during static initialization for each transform type
#define AUTO_REGISTER_TYPED_EXECUTOR(In, Out, Params)             \
    namespace {                                                   \
    static AutoRegisterTypedExecutor<In, Out, Params>             \
            auto_register_typed_executor_##In##_##Out##_##Params; \
    }

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_ELEMENT_REGISTRY_HPP

/**
 * @file TransformPipeline.hpp
 * @brief Composable multi-step transform pipeline supporting container, batch, lazy-view, and scalar-projection execution
 *
 * Compiles ordered sequences of element-wise, time-grouped, container, and reduction steps into
 * fused execution segments with pre-bound parameter executors and `PipelineValueStore` bindings.
 * Pure element-wise chains share a single `CompiledBatchStep` compiler and L1-chunked (`512`-element)
 * `BatchVariant` ping-pong loop across both timestamped container assembly (`PipelineOutputBuilder`)
 * and direct row-ordered batch evaluation, returning expected configuration, lookup, type, binding,
 * and cooperative-cancellation failures via `std::expected<..., PipelineError>`.
 *
 * @note Owns pipeline step composition and the four pipeline execution surfaces (container-to-container,
 *       row-ordered `BatchVariant` batch execution, lazy range views, and per-element value projections);
 *       `DataManager` key lookup and bound `EntityRegistry::commitOpNode` recording belong to
 *       `DataManagerIntegration` and commands.
 */
#ifndef NEURALYZER_V2_TRANSFORM_PIPELINE_HPP
#define NEURALYZER_V2_TRANSFORM_PIPELINE_HPP

#include "ElementRegistry.hpp"
#include "PipelineError.hpp"
#include "PipelineValueStore/PipelineValueStore.hpp"
#include "RangeReductionStep.hpp"
#include "TransformTypes.hpp"
#include "detail/ExtractElement.hpp"
#include "detail/PipelineStep.hpp"
#include "detail/ReductionStep.hpp"
#include "extension/ParameterBinding.hpp"
#include "extension/ValueProjectionTypes.hpp"

#include "DataManager/DataManagerTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"

#include <any>
#include <cassert>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <type_traits>
#include <typeindex>
#include <utility>
#include <variant>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

using Neuralyzer::TypeTraits::ElementFor_t;

/**
 * @brief Step recipes, temporal coupling stencil, and flat-index mapping captured during
 *        a pipeline execution pass when requested by a bound `DataManager` or preview endpoint.
 */
struct PipelineExecutionProvenance {
    Neuralyzer::Entity::Lineage::MappingDescriptor mapping{
            Neuralyzer::Entity::Lineage::AffineBijection1To1{}};
    Neuralyzer::Entity::Lineage::CouplingStencil stencil{
            Neuralyzer::Entity::Lineage::PointwiseCoupling{}};
    std::vector<Neuralyzer::Entity::Lineage::StepRecipe> steps;
};

// ============================================================================
// Transform Pipeline
// ============================================================================

/**
 * @brief Builder and executor for chaining element-wise, time-grouped, container, and reduction steps.
 *
 * Exposes four execution categories tailored to different ownership and allocation boundaries:
 * 1. **Container-to-Container Execution** (@see execute, @see executePipeline,
 *    @see executePipelineWithProvenance): evaluates a timestamped container (selecting L1-chunked
 *    `BatchVariant` fusion automatically when all steps are element-wise, and supporting
 *    pre-reductions, time-grouped segments, and container transforms via `executePipeline`) and
 *    materializes a new timestamped `OutputContainer` with optional provenance capture.
 * 2. **Row-Ordered Batch Execution** (@see executeElementBatch): evaluates an element-wise step slice
 *    `[begin_step, end_step)` directly over a contiguous `BatchVariant` (`std::vector<In> -> std::vector<Out>`)
 *    using the shared L1-chunked batch loop, forwarding `ComputeContext` and preserving caller
 *    element ordering without allocating an `OutputContainer`.
 * 3. **Lazy Range and View Execution** (@see executeFromView, @see executeAsView,
 *    @see executeAsViewTyped): wraps an input `(TimeFrameIndex, Element)` range in a lazy
 *    `std::views::transform` adaptor yielding transformed elements on demand without intermediate
 *    container allocation or `ComputeContext` propagation.
 * 4. **Per-Element Scalar Value Projection** (@see bindValueProjectionV2): compiles an element-wise
 *    pipeline with `PipelineValueStore` parameter bindings into a reusable per-element scalar functor.
 */
class TransformPipeline {
public:
    TransformPipeline() = default;

    /// @name Step Construction
    /// @{
    template<typename Params>
    TransformPipeline & addStep(std::string const & transform_name, Params params) {
        steps_.emplace_back(transform_name, std::move(params));
        return *this;
    }

    TransformPipeline & addStep(std::string const & transform_name) {
        steps_.emplace_back(transform_name);
        return *this;
    }

    TransformPipeline & addStep(PipelineStep step) {
        steps_.push_back(std::move(step));
        return *this;
    }

    template<typename Params>
    TransformPipeline & addStepWithBindings(
            std::string const & transform_name,
            Params params,
            std::map<std::string, std::string> bindings) {
        PipelineStep step(transform_name, std::move(params));
        step.param_bindings = std::move(bindings);
        steps_.push_back(std::move(step));
        return *this;
    }
    /// @}

    /// @name Pre-Execution and Terminal Range Reductions
    /// @{

    /**
     * @brief Append a registered stateless pre-reduction step whose result is stored in
     *        `PipelineValueStore` under @p output_key.
     */
    TransformPipeline & addPreReduction(std::string const & reduction_name,
                                        std::string const & output_key);

    TransformPipeline & addPreReduction(ReductionStep step) {
        pre_reductions_.push_back(std::move(step));
        return *this;
    }

    TransformPipeline & addPreReductions(std::vector<ReductionStep> reductions) {
        for (auto & r: reductions) {
            pre_reductions_.push_back(std::move(r));
        }
        return *this;
    }

    [[nodiscard]] bool hasPreReductions() const noexcept {
        return !pre_reductions_.empty();
    }

    [[nodiscard]] std::vector<ReductionStep> const & getPreReductions() const noexcept {
        return pre_reductions_;
    }

    void clearPreReductions() noexcept {
        pre_reductions_.clear();
    }

    // ========================================================================
    // Terminal Range Reduction
    // ========================================================================

    /**
     * @brief Set the terminal range reduction by registered name and type-erased parameters.
     */
    TransformPipeline & setRangeReductionErased(std::string const & reduction_name,
                                                std::any params);

    [[nodiscard]] bool hasRangeReduction() const noexcept {
        return range_reduction_.has_value();
    }

    [[nodiscard]] std::optional<RangeReductionStep> const & getRangeReduction() const noexcept {
        return range_reduction_;
    }

    /**
     * @brief Return a copy with all step parameter bindings applied from @p store.
     */
    [[nodiscard]] std::expected<TransformPipeline, PipelineError>
    withBoundParameters(PipelineValueStore const & store) const;

    void clearRangeReduction() noexcept {
        range_reduction_.reset();
    }
    /// @}

    /// @name Container-to-Container Execution
    /// @brief Materialize a timestamped `OutputContainer` from a typed `.elements()` container.
    /// @see executePipeline
    /// @see executePipelineWithProvenance
    /// @see executeElementBatch
    /// @{

    /**
     * @brief Execute element-wise and time-grouped segments on @p input and return a boxed
     *        `DataTypeVariant` output container, optionally recording provenance.
     *
     * Automatically selects single-pass L1-chunked (`512`-element) `BatchVariant` fusion whenever
     * all steps are element-wise.
     *
     * @see executePipeline
     * @see executePipelineWithProvenance
     */
    template<typename InputContainer>
    [[nodiscard]] std::expected<DataTypeVariant, PipelineError> execute(
            InputContainer const & input,
            PipelineExecutionProvenance * out_provenance,
            ComputeContext const & ctx = {}) const;

    /**
     * @brief Convenience overload of `execute` without provenance capture.
     */
    template<typename InputContainer>
    [[nodiscard]] std::expected<DataTypeVariant, PipelineError> execute(
            InputContainer const & input,
            ComputeContext const & ctx = {}) const {
        return execute<InputContainer>(input, nullptr, ctx);
    }
    /// @}

    /// @name Row-Ordered Batch Execution
    /// @brief Execute element-wise step slices directly over contiguous `BatchVariant` buffers.
    /// @see execute
    /// @see executeFromView
    /// @{

    /**
     * @brief Execute element-wise steps `[begin_step, end_step)` over a contiguous `BatchVariant`
     *        without constructing an `OutputContainer`.
     *
     * Reuses the shared L1-chunked (`512`-element) batch loop used by `execute`, preserving caller
     * element order `0..N-1` (including unsorted or overlapping `ClockTicksInterval`, `ClockTicks`,
     * or `EntityId` spans) and forwarding @p ctx (`payload_provider`, cancellation, progress) to
     * every step. When `begin_step == resolved_end`, returns @p input unchanged.
     *
     * @param input Contiguous `std::vector<InElement>` wrapped in `BatchVariant`
     * @param ctx Execution context supplying `payload_provider` and cancellation callbacks
     * @param begin_step Inclusive starting step index (`0 <= begin_step <= end_step`)
     * @param end_step Exclusive ending step index (`std::nullopt` selects `size()`)
     * @return Transformed `BatchVariant` of identical length, or `PipelineError` on out-of-range
     *         indices, container/time-grouped steps in the slice, type mismatch, or cancellation
     *
     * @see execute
     * @see executePipeline
     */
    [[nodiscard]] std::expected<BatchVariant, PipelineError> executeElementBatch(
            BatchVariant input,
            ComputeContext const & ctx = {},
            std::size_t begin_step = 0U,
            std::optional<std::size_t> end_step = std::nullopt) const;
    /// @}

    /// @name Pipeline Inspection
    /// @{
    size_t size() const { return steps_.size(); }

    bool empty() const { return steps_.empty(); }

    std::string const & getStepName(size_t index) const {
        return steps_.at(index).transform_name;
    }

    [[nodiscard]] std::vector<std::string> getStepNames() const {
        std::vector<std::string> names;
        names.reserve(steps_.size());
        for (auto const & step: steps_) {
            names.push_back(step.transform_name);
        }
        return names;
    }

    PipelineStep const & getStep(size_t index) const {
        return steps_.at(index);
    }

    [[nodiscard]] bool isElementWiseOnly() const {
        if (steps_.empty()) return true;

        auto & registry = ElementRegistry::instance();
        for (auto const & step: steps_) {
            auto const * meta = registry.getMetadata(step.transform_name);
            if (!meta || meta->is_time_grouped) {
                return false;
            }
        }
        return true;
    }

    /**
     * @brief Compute the sequentially composed `CouplingStencil` across all steps and pre-reductions.
     */
    [[nodiscard]] Neuralyzer::Entity::Lineage::CouplingStencil computeCouplingStencil() const;
    /// @}

    /// @name Lazy Range and View Execution
    /// @brief Pull-based `std::views::transform` adaptors over `(TimeFrameIndex, Element)` ranges
    ///        (single-element evaluation without intermediate container allocation or `ComputeContext`).
    /// @see executeElementBatch
    /// @see execute
    /// @{

    /**
     * @brief Validate an element-wise step chain eagerly and return a lazy view yielding
     *        `(TimeFrameIndex, ElementVariant)` pairs.
     *
     * @note Does not forward `ComputeContext` or support time-grouped / container steps; prefer
     *       `executeElementBatch` or `execute` when context-aware transforms or L1 batching are needed.
     * @see executeAsView
     * @see executeElementBatch
     */
    template<typename InputElement, std::ranges::input_range View>
    [[nodiscard]] auto executeFromView(View && view) const {
        using ComposedFn = std::function<ElementVariant(InputElement const &)>;

        auto make_view = [](View && v, ComposedFn fn) {
            return std::forward<View>(v) |
                   std::views::transform([composed_fn = std::move(fn)](auto const & elem) {
                       auto const time = extractTime(elem);
                       InputElement const & input_ref =
                               extractElement<decltype(elem), InputElement>(elem);
                       ElementVariant output_any = composed_fn(input_ref);
                       return std::make_pair(time, std::move(output_any));
                   });
        };
        using ViewResultType = decltype(make_view(std::forward<View>(view), ComposedFn{}));
        using ReturnType = std::expected<ViewResultType, PipelineError>;

        if (steps_.empty()) {
            return ReturnType{std::unexpected(PipelineError{
                    .code = PipelineErrorCode::EmptyPipeline,
                    .message = "Pipeline has no steps"})};
        }

        auto & registry = ElementRegistry::instance();

        std::type_index expected_in_type = typeid(InputElement);
        for (size_t i = 0; i < steps_.size(); ++i) {
            auto const & step = steps_[i];
            auto const * meta = registry.getMetadata(step.transform_name);
            if (!meta) {
                return ReturnType{std::unexpected(PipelineError{
                        .code = PipelineErrorCode::UnknownTransform,
                        .step_index = i,
                        .operation_name = step.transform_name,
                        .message = "Transform not found: " + step.transform_name})};
            }
            if (meta->is_time_grouped) {
                return ReturnType{std::unexpected(PipelineError{
                        .code = PipelineErrorCode::UnsupportedOperation,
                        .step_index = i,
                        .operation_name = step.transform_name,
                        .message = "executeFromView() does not support time-grouped transforms. "
                                   "Use execute() instead for pipelines with time-grouped steps."})};
            }
            if (meta->input_type != expected_in_type) {
                return ReturnType{std::unexpected(PipelineError{
                        .code = PipelineErrorCode::InputTypeMismatch,
                        .step_index = i,
                        .operation_name = step.transform_name,
                        .message = "Step input type mismatch in executeFromView(): " +
                                   step.transform_name})};
            }
            expected_in_type = meta->output_type;
        }

        auto const & head_step = steps_.front();
        auto const * head_meta = registry.getMetadata(head_step.transform_name);
        auto head_executor = registry.createTypedExecutor(
                head_step.transform_name,
                TypeTriple{std::type_index(typeid(InputElement)),
                           head_meta->output_type,
                           head_meta->params_type},
                head_step.params);
        if (!head_executor.has_value()) {
            head_executor.error().step_index = 0U;
            return ReturnType{std::unexpected(std::move(head_executor.error()))};
        }
        auto shared_head_executor = std::shared_ptr<IParamExecutor const>(std::move(*head_executor));

        auto head_fn = [executor = std::move(shared_head_executor),
                        name = head_step.transform_name](InputElement const & input) -> ElementVariant {
            std::any input_any{input};
            auto res = executor->executeAny(name, input_any);
            assert(res.has_value());
            return std::move(*res);
        };

        std::vector<std::function<ElementVariant(ElementVariant)>> tail_chain;
        tail_chain.reserve(steps_.size() - 1);

        for (size_t i = 1; i < steps_.size(); ++i) {
            auto const & step = steps_[i];
            auto const * meta = registry.getMetadata(step.transform_name);
            auto tail_fn = buildTypeErasedFunction(step, meta);
            if (!tail_fn.has_value()) {
                tail_fn.error().step_index = i;
                return ReturnType{std::unexpected(std::move(tail_fn.error()))};
            }
            tail_chain.push_back(std::move(*tail_fn));
        }

        ComposedFn composed_fn = [head = std::move(head_fn),
                                  tail = std::move(tail_chain)](InputElement const & input) -> ElementVariant {
            ElementVariant current = head(input);
            for (auto const & transform: tail) {
                current = transform(std::move(current));
            }
            return current;
        };

        return ReturnType{make_view(std::forward<View>(view), std::move(composed_fn))};
    }

    /**
     * @brief Execute the pipeline and return a lazy view wrapped in `std::expected`.
     */
    template<typename InputContainer>
        requires requires(InputContainer const & c) { c.elements(); }
    [[nodiscard]] auto executeAsView(InputContainer const & input) const {
        using InputElement = ElementFor_t<InputContainer>;
        return executeFromView<InputElement>(input.elements());
    }

    /**
     * @brief Execute pipeline as view with explicit output type wrapped in `std::expected`.
     */
    template<typename InputContainer, typename OutElement>
        requires requires(InputContainer const & c) { c.elements(); }
    [[nodiscard]] auto executeAsViewTyped(InputContainer const & input) const {
        auto any_view = executeAsView(input);

        auto wrap_typed = [](auto base_view) {
            return std::move(base_view) | std::views::transform([](auto pair) {
                       auto * typed = std::get_if<OutElement>(&pair.second);
                       assert(typed != nullptr);
                       return std::make_pair(pair.first, std::move(*typed));
                   });
        };
        using TypedViewType = decltype(wrap_typed(std::move(*any_view)));
        using ReturnType = std::expected<TypedViewType, PipelineError>;

        if (!any_view.has_value()) {
            return ReturnType{std::unexpected(std::move(any_view.error()))};
        }

        auto const * last_meta =
                ElementRegistry::instance().getMetadata(steps_.back().transform_name);
        if (!last_meta || last_meta->output_type != typeid(OutElement)) {
            return ReturnType{std::unexpected(PipelineError{
                    .code = PipelineErrorCode::OutputTypeMismatch,
                    .step_index = steps_.size() - 1U,
                    .operation_name = steps_.back().transform_name,
                    .message = "executeAsViewTyped() output element type mismatch"})};
        }

        return ReturnType{wrap_typed(std::move(*any_view))};
    }
    /// @}

private:
    [[nodiscard]] static std::expected<std::function<ElementVariant(ElementVariant)>, PipelineError>
    buildTypeErasedFunction(
            PipelineStep const & step,
            TransformMetadata const * meta);

    [[nodiscard]] static std::expected<std::function<ElementVariant(ElementVariant)>, PipelineError>
    buildTypeErasedFunctionWithParams(
            PipelineStep const & step,
            std::type_index input_type,
            std::type_index output_type,
            std::type_index params_type);

    std::vector<PipelineStep> steps_;
    std::vector<ReductionStep> pre_reductions_;
    std::optional<RangeReductionStep> range_reduction_;
};

// ============================================================================
// Per-Element Scalar Value Projection & Variant Container Execution
// ============================================================================

/// @name Per-Element Scalar Value Projection
/// @brief Compile an element-wise pipeline with `PipelineValueStore` bindings into a per-element functor.
/// @see TransformPipeline::executeElementBatch
/// @see TransformPipeline::withBoundParameters
/// @{

/**
 * @brief Bind an element-wise pipeline with parameter bindings to produce a reusable
 *        `PipelineValueStore -> (InElement const & -> Value)` projection factory.
 *
 * @note Evaluates single elements without `ComputeContext` propagation; prefer
 *       `TransformPipeline::withBoundParameters` + `TransformPipeline::executeElementBatch`
 *       for context-aware or contiguous batch execution.
 * @see TransformPipeline::executeElementBatch
 * @see TransformPipeline::withBoundParameters
 */
template<typename InElement, typename Value>
[[nodiscard]] std::expected<ValueProjectionFactoryV2<InElement, Value>, PipelineError>
bindValueProjectionV2(TransformPipeline const & pipeline);
/// @}

/// @name Variant Container-to-Container Execution
/// @brief Execute pipelines (including container-level transform steps) over `DataTypeVariant` handles.
/// @see TransformPipeline::execute
/// @see TransformPipeline::executeElementBatch
/// @{

/**
 * @brief Execute @p pipeline (element-wise, time-grouped, and/or container steps) on a
 *        `DataTypeVariant` container without provenance capture.
 *
 * @see executePipelineWithProvenance
 * @see TransformPipeline::execute
 */
[[nodiscard]] std::expected<DataTypeVariant, PipelineError> executePipeline(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        ComputeContext const & ctx = {});

/**
 * @brief Execute @p pipeline on a `DataTypeVariant` container and capture provenance recipes,
 *        coupling stencil, and flat-index mapping for bound `OpNode` commitment.
 *
 * @see executePipeline
 * @see TransformPipeline::execute
 */
[[nodiscard]] std::expected<DataTypeVariant, PipelineError> executePipelineWithProvenance(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        PipelineExecutionProvenance & out_provenance,
        ComputeContext const & ctx = {});
/// @}

extern template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<RaggedAnalogTimeSeries>(
        RaggedAnalogTimeSeries const &, PipelineExecutionProvenance *, ComputeContext const &) const;
extern template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<AnalogTimeSeries>(
        AnalogTimeSeries const &, PipelineExecutionProvenance *, ComputeContext const &) const;
extern template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<MaskData>(
        MaskData const &, PipelineExecutionProvenance *, ComputeContext const &) const;
extern template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<LineData>(
        LineData const &, PipelineExecutionProvenance *, ComputeContext const &) const;
extern template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<PointData>(
        PointData const &, PipelineExecutionProvenance *, ComputeContext const &) const;

// ============================================================================
// Template Implementations: Value Projection Binding
// ============================================================================

namespace detail {

template<typename InElement>
[[nodiscard]] auto extractProjectionInitialVariant(InElement const & input) -> ElementVariant {
    if constexpr (std::is_constructible_v<ElementVariant, InElement>) {
        return ElementVariant{input};
    } else {
        return ElementVariant{input.time()};
    }
}

template<typename InElement>
[[nodiscard]] std::type_index projectionInitialElementType() noexcept {
    if constexpr (std::is_constructible_v<ElementVariant, InElement>) {
        return std::type_index(typeid(InElement));
    } else {
        using TimeT = std::remove_cvref_t<decltype(std::declval<InElement const &>().time())>;
        return std::type_index(typeid(TimeT));
    }
}

}// namespace detail

template<typename InElement, typename Value>
std::expected<ValueProjectionFactoryV2<InElement, Value>, PipelineError>
bindValueProjectionV2(TransformPipeline const & pipeline) {
    if (pipeline.empty()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::EmptyPipeline,
                .message = "Pipeline has no steps"});
    }

    auto & registry = ElementRegistry::instance();
    std::type_index expected_in_type = detail::projectionInitialElementType<InElement>();

    for (size_t i = 0; i < pipeline.size(); ++i) {
        auto const & step = pipeline.getStep(i);
        auto const * meta = registry.getMetadata(step.transform_name);
        if (!meta) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnknownTransform,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "Transform not found: " + step.transform_name});
        }
        if (meta->is_time_grouped) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnsupportedOperation,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "bindValueProjectionV2 does not support time-grouped transforms. "
                               "Step '" +
                               step.transform_name + "' is time-grouped."});
        }
        if (meta->input_type != expected_in_type) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::InputTypeMismatch,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "Step input type mismatch in bindValueProjectionV2: " +
                               step.transform_name});
        }
        if (!step.param_bindings.empty() && !hasBindingApplicator(meta->params_type)) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::ParameterBindingError,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "No binding applicator registered for step parameters: " +
                               step.transform_name});
        }
        auto base_exec = registry.createTypedExecutor(
                step.transform_name,
                TypeTriple{meta->input_type, meta->output_type, meta->params_type},
                step.params);
        if (!base_exec.has_value()) {
            base_exec.error().step_index = i;
            return std::unexpected(std::move(base_exec.error()));
        }
        expected_in_type = meta->output_type;
    }

    if (expected_in_type != std::type_index(typeid(Value))) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::OutputTypeMismatch,
                .message = "bindValueProjectionV2 output element type does not match requested Value type"});
    }

    return ValueProjectionFactoryV2<InElement, Value>{
            [pipeline](PipelineValueStore const & store) -> ValueProjectionFn<InElement, Value> {
                auto & reg = ElementRegistry::instance();

                std::vector<std::function<ElementVariant(ElementVariant const &)>> chain;
                chain.reserve(pipeline.size());

                for (size_t i = 0; i < pipeline.size(); ++i) {
                    auto const & step = pipeline.getStep(i);
                    auto const * meta = reg.getMetadata(step.transform_name);
                    assert(meta != nullptr);

                    std::any params_copy = step.params;
                    if (!step.param_bindings.empty()) {
                        params_copy = tryApplyBindingsErased(
                                meta->params_type,
                                step.params,
                                step.param_bindings,
                                store);
                    }

                    auto executor = reg.createTypedExecutor(
                            step.transform_name,
                            TypeTriple{meta->input_type, meta->output_type, meta->params_type},
                            params_copy);
                    assert(executor.has_value());
                    auto shared_executor = std::shared_ptr<IParamExecutor const>(std::move(*executor));

                    chain.push_back([exec = std::move(shared_executor),
                                     name = step.transform_name](
                                            ElementVariant const & input) -> ElementVariant {
                        auto res = exec->execute(name, input);
                        assert(res.has_value());
                        return std::move(*res);
                    });
                }

                return [chain = std::move(chain)](InElement const & input) -> Value {
                    ElementVariant current = detail::extractProjectionInitialVariant(input);
                    for (auto const & fn: chain) {
                        current = fn(current);
                    }
                    auto const * val = std::get_if<Value>(&current);
                    assert(val != nullptr);
                    return *val;
                };
            }};
}

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_TRANSFORM_PIPELINE_HPP

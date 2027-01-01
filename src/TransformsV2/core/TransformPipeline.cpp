#include "TransformPipeline.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "core/ElementRegistry.hpp"
#include "core/RangeReductionRegistry.hpp"
#include "core/TransformCouplingCatalog.hpp"
#include "detail/ContainerMappingDerivation.hpp"
#include "detail/ExtractElement.hpp"
#include "detail/PipelineOutputBuilder.hpp"
#include "extension/ParameterBinding.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>

namespace Neuralyzer::Transforms::V2 {

using Neuralyzer::TypeTraits::ElementFor_t;

namespace {

[[nodiscard]] bool isOrdinalTensorVariant(DataTypeVariant const & var) noexcept {
    auto const * tptr = std::get_if<std::shared_ptr<TensorData>>(&var);
    return tptr != nullptr && *tptr != nullptr && (*tptr)->rowType() == RowType::Ordinal;
}

void populatePipelineStepRecipesAndStencil(
        TransformPipeline const & pipeline,
        PipelineExecutionProvenance & out_provenance,
        std::span<std::uint8_t const> const step_input_is_ordinal_tensor = {}) {
    using namespace Neuralyzer::Entity::Lineage;
    auto const & registry = ElementRegistry::instance();
    auto const & catalog = TransformCouplingCatalog::instance();

    out_provenance.steps.clear();
    out_provenance.steps.reserve(pipeline.size());
    CouplingStencil composed = pipeline.hasPreReductions()
                                       ? CouplingStencil{GlobalMomentCoupling{.couples_all_times = true}}
                                       : CouplingStencil{PointwiseCoupling{}};

    for (std::size_t i = 0U; i < pipeline.size(); ++i) {
        auto const & step = pipeline.getStep(i);
        std::string const params_json =
                registry.serializeParameters(step.transform_name, step.params);
        CouplingStencil step_stencil =
                catalog.resolveStencil(step.transform_name, params_json);
        if (i < step_input_is_ordinal_tensor.size() && step_input_is_ordinal_tensor[i] != 0U &&
            std::holds_alternative<WindowStencil>(step_stencil)) {
            // WindowStencil bounds cross-row coupling in physical ClockTicks/TimeFrameIndex units.
            // On RowType::Ordinal tensors there is no physical clock axis, so cross-row window
            // coupling (e.g. TensorImputeShortGaps) can bridge arbitrary upstream ClockTicks gaps.
            step_stencil = GlobalMomentCoupling{
                    .couples_all_times = true,
                    .estimated_dofs = 1U};
        }
        composed = composeCouplingStencils(composed, step_stencil);
        out_provenance.steps.push_back(StepRecipe{
                .operation_name = step.transform_name,
                .params_json = params_json});
    }
    out_provenance.stencil = composed;
}

[[nodiscard]] std::expected<DataTypeVariant, PipelineError> executePipelineInternal(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        PipelineExecutionProvenance * out_provenance,
        ComputeContext const & ctx) {
    if (pipeline.empty()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::EmptyPipeline,
                .message = "Pipeline has no steps"});
    }

    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .message = "Computation cancelled"});
    }

    auto & registry = ElementRegistry::instance();

    bool has_container_step = false;
    for (size_t i = 0; i < pipeline.size(); ++i) {
        if (registry.isContainerTransform(pipeline.getStep(i).transform_name)) {
            has_container_step = true;
            break;
        }
    }

    if (has_container_step) {
        DataTypeVariant current = input;
        bool has_composed_mapping = false;
        Neuralyzer::Entity::Lineage::MappingDescriptor composed_mapping{
                Neuralyzer::Entity::Lineage::AffineBijection1To1{}};
        std::vector<std::uint8_t> step_input_is_ordinal_tensor;
        if (out_provenance != nullptr) {
            step_input_is_ordinal_tensor.assign(pipeline.size(), 0U);
        }

        for (size_t i = 0; i < pipeline.size(); ++i) {
            if (ctx.shouldCancel()) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::Cancelled,
                        .step_index = i,
                        .message = "Computation cancelled"});
            }
            if (out_provenance != nullptr) {
                step_input_is_ordinal_tensor[i] = isOrdinalTensorVariant(current) ? 1U : 0U;
            }
            auto const & step = pipeline.getStep(i);
            if (registry.isContainerTransform(step.transform_name)) {
                std::optional<Neuralyzer::Entity::Lineage::MappingDescriptor> step_emitted_map;
                ComputeContext step_ctx = ctx;
                if (out_provenance != nullptr) {
                    step_ctx.output_mapping = &step_emitted_map;
                }
                auto next_data = registry.executeContainerTransformDynamic(
                        step.transform_name, current, step.params, step_ctx);
                if (!next_data.has_value()) {
                    next_data.error().step_index = i;
                    return std::unexpected(std::move(next_data.error()));
                }
                if (out_provenance != nullptr) {
                    auto step_map = step_emitted_map.has_value()
                                            ? std::move(*step_emitted_map)
                                            : deriveContainerTransformMapping(current, *next_data);
                    composed_mapping = has_composed_mapping
                                               ? Neuralyzer::Entity::Lineage::composeFlatIndexMappings(
                                                         composed_mapping, step_map)
                                               : std::move(step_map);
                    has_composed_mapping = true;
                }
                current = std::move(*next_data);
            } else {
                TransformPipeline single_step_pipeline;
                single_step_pipeline.addStep(step);
                PipelineExecutionProvenance step_prov;
                auto step_res = std::visit(
                        [&](auto const & ptr) -> std::expected<DataTypeVariant, PipelineError> {
                            using T = typename std::remove_reference_t<decltype(*ptr)>;
                            if (!ptr) {
                                return std::unexpected(PipelineError{
                                        .code = PipelineErrorCode::MissingInputSource,
                                        .step_index = i,
                                        .operation_name = step.transform_name,
                                        .message = "Input container pointer is null"});
                            }
                            if constexpr (Neuralyzer::TypeTraits::HasDataTraits<T> &&
                                          requires { ptr->elements(); }) {
                                return single_step_pipeline.execute<T>(
                                        *ptr, out_provenance ? &step_prov : nullptr, ctx);
                            } else {
                                return std::unexpected(PipelineError{
                                        .code = PipelineErrorCode::InputTypeMismatch,
                                        .step_index = i,
                                        .operation_name = step.transform_name,
                                        .message = "Unsupported input container type in variant"});
                            }
                        },
                        current);
                if (!step_res.has_value()) {
                    step_res.error().step_index = i;
                    return std::unexpected(std::move(step_res.error()));
                }
                if (out_provenance != nullptr) {
                    composed_mapping = has_composed_mapping
                                               ? Neuralyzer::Entity::Lineage::composeFlatIndexMappings(
                                                         composed_mapping, step_prov.mapping)
                                               : std::move(step_prov.mapping);
                    has_composed_mapping = true;
                }
                current = std::move(*step_res);
            }
        }
        if (out_provenance != nullptr) {
            out_provenance->mapping = std::move(composed_mapping);
            populatePipelineStepRecipesAndStencil(
                    pipeline, *out_provenance, step_input_is_ordinal_tensor);
        }
        return current;
    }

    auto result = std::visit(
            [&](auto const & ptr) -> std::expected<DataTypeVariant, PipelineError> {
                using T = typename std::remove_reference_t<decltype(*ptr)>;
                if (!ptr) {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::MissingInputSource,
                            .message = "Input container pointer is null"});
                }
                if constexpr (Neuralyzer::TypeTraits::HasDataTraits<T> &&
                              requires { ptr->elements(); }) {
                    return pipeline.execute<T>(*ptr, out_provenance, ctx);
                } else {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::InputTypeMismatch,
                            .message = "Unsupported input container type in variant"});
                }
            },
            input);
    if (!result.has_value()) {
        return result;
    }
    if (out_provenance != nullptr) {
        populatePipelineStepRecipesAndStencil(pipeline, *out_provenance);
    }
    return result;
}

using CompiledBatchStep = std::pair<std::string, std::shared_ptr<IParamExecutor const>>;
constexpr std::size_t kL1BatchChunkSize = 512U;

struct CompiledElementBatchChain {
    std::vector<CompiledBatchStep> steps;
    std::type_index output_type = typeid(void);
};

struct Segment {
    bool is_element_wise = false;
    std::vector<std::size_t> step_indices;
    std::type_index input_type = typeid(void);
    std::type_index output_type = typeid(void);
    std::vector<CompiledBatchStep> batch_steps;
    std::function<std::expected<BatchVariant, PipelineError>(BatchVariant const &)> time_grouped_fn;
};

[[nodiscard]] bool pushToBatch(BatchVariant & batch, ElementVariant const & element) {
    return std::visit(
            [&](auto & vec, auto const & elem) -> bool {
                using VecT = std::decay_t<decltype(vec)>;
                using ElemT = std::decay_t<decltype(elem)>;
                if constexpr (std::is_same_v<typename VecT::value_type, ElemT>) {
                    vec.push_back(elem);
                    return true;
                } else {
                    return false;
                }
            },
            batch, element);
}

[[nodiscard]] BatchVariant initBatchFromElement(ElementVariant const & element) {
    return std::visit(
            [](auto const & elem) -> BatchVariant {
                using ElemT = std::decay_t<decltype(elem)>;
                return std::vector<ElemT>{elem};
            },
            element);
}

[[nodiscard]] std::size_t getBatchSize(BatchVariant const & batch) {
    return std::visit([](auto const & vec) { return vec.size(); }, batch);
}

[[nodiscard]] std::expected<void, PipelineError> executePreReductionsErased(
        std::span<ReductionStep const> const pre_reductions,
        std::any const & input_span_any,
        PipelineValueStore & store) {
    if (pre_reductions.empty()) {
        return {};
    }

    auto & registry = RangeReductionRegistry::instance();

    for (std::size_t i = 0U; i < pre_reductions.size(); ++i) {
        auto const & reduction = pre_reductions[i];
        std::any const params_to_use = reduction.params.has_value()
                                               ? reduction.params
                                               : std::any{NoReductionParams{}};

        auto result_any = registry.executeErased(
                reduction.reduction_name,
                reduction.input_type,
                input_span_any,
                params_to_use);
        if (!result_any.has_value()) {
            result_any.error().step_index = i;
            return std::unexpected(std::move(result_any.error()));
        }

        if (reduction.output_type == std::type_index(typeid(float))) {
            if (auto const * v = std::any_cast<float>(&result_any->value)) {
                store.set(reduction.output_key, *v);
            }
        } else if (reduction.output_type == std::type_index(typeid(double))) {
            if (auto const * v = std::any_cast<double>(&result_any->value)) {
                store.set(reduction.output_key, static_cast<float>(*v));
            }
        } else if (reduction.output_type == std::type_index(typeid(int))) {
            if (auto const * v = std::any_cast<int>(&result_any->value)) {
                store.set(reduction.output_key, *v);
            }
        } else if (reduction.output_type == std::type_index(typeid(int64_t))) {
            if (auto const * v = std::any_cast<int64_t>(&result_any->value)) {
                store.set(reduction.output_key, *v);
            }
        } else if (reduction.output_type == std::type_index(typeid(std::string))) {
            if (auto const * v = std::any_cast<std::string>(&result_any->value)) {
                store.set(reduction.output_key, *v);
            }
        }
    }
    return {};
}

template<typename InputElement>
[[nodiscard]] std::expected<void, PipelineError> executePreReductions(
        std::span<ReductionStep const> const pre_reductions,
        std::span<InputElement const> const input_span,
        PipelineValueStore & store) {
    return executePreReductionsErased(pre_reductions, std::any{input_span}, store);
}

[[nodiscard]] std::expected<void, PipelineError> applyBindingsToSteps(
        std::span<PipelineStep const> const steps,
        PipelineValueStore const & store) {
    for (std::size_t i = 0U; i < steps.size(); ++i) {
        auto const & step = steps[i];
        if (step.hasBindings()) {
            if (auto ok = step.applyBindings(store); !ok.has_value()) {
                ok.error().step_index = i;
                return std::unexpected(std::move(ok.error()));
            }
        }
    }
    return {};
}

[[nodiscard]] std::expected<CompiledElementBatchChain, PipelineError> compileElementBatchSteps(
        std::span<PipelineStep const> const steps,
        std::type_index const initial_input_type,
        std::size_t const begin_step,
        std::size_t const end_step) {
    if (begin_step > end_step || end_step > steps.size()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnsupportedOperation,
                .step_index = begin_step,
                .message = "Element batch step slice is out of bounds"});
    }

    auto const & registry = ElementRegistry::instance();
    CompiledElementBatchChain compiled;
    compiled.steps.reserve(end_step - begin_step);

    std::type_index expected_in_type = initial_input_type;
    for (std::size_t i = begin_step; i < end_step; ++i) {
        auto const & step = steps[i];
        auto const * meta = registry.getMetadata(step.transform_name);
        if (meta == nullptr) {
            if (registry.isContainerTransform(step.transform_name)) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::UnsupportedOperation,
                        .step_index = i,
                        .operation_name = step.transform_name,
                        .message = "Element batch execution does not support container transforms: " +
                                   step.transform_name});
            }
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
                    .message = "Element batch execution does not support time-grouped transforms: " +
                               step.transform_name});
        }
        if (meta->input_type != expected_in_type) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::InputTypeMismatch,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "Step input type mismatch for transform: " + step.transform_name});
        }
        auto executor = registry.createTypedExecutor(
                step.transform_name,
                TypeTriple{
                        .input_type = meta->input_type,
                        .output_type = meta->output_type,
                        .params_type = meta->params_type},
                step.params);
        if (!executor.has_value()) {
            executor.error().step_index = i;
            return std::unexpected(std::move(executor.error()));
        }
        compiled.steps.emplace_back(
                step.transform_name,
                std::shared_ptr<IParamExecutor const>(std::move(*executor)));
        expected_in_type = meta->output_type;
    }

    compiled.output_type = expected_in_type;
    return compiled;
}

[[nodiscard]] std::expected<BatchVariant *, PipelineError> runCompiledBatchSteps(
        std::span<CompiledBatchStep const> const batch_steps,
        BatchVariant & primary,
        ComputeContext const & ctx,
        BatchVariant & scratch,
        std::size_t const base_step_index = 0U) {
    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .step_index = base_step_index,
                .message = "Computation cancelled"});
    }

    BatchVariant * curr = &primary;
    BatchVariant * next = &scratch;
    for (std::size_t idx = 0U; idx < batch_steps.size(); ++idx) {
        auto const & [step_name, exec_ptr] = batch_steps[idx];
        if (auto ok = exec_ptr->executeBatchErased(step_name, *curr, *next, ctx);
            !ok.has_value()) {
            if (!ok.error().step_index.has_value()) {
                ok.error().step_index = base_step_index + idx;
            }
            return std::unexpected(std::move(ok.error()));
        }
        if (ctx.shouldCancel()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::Cancelled,
                    .step_index = base_step_index + idx,
                    .operation_name = step_name,
                    .message = "Computation cancelled"});
        }
        std::swap(curr, next);
    }
    return curr;
}

template<typename InputContainer>
[[nodiscard]] std::size_t estimateInputElementCount(InputContainer const & input) {
    if constexpr (requires { input.getNumSamples(); }) {
        return input.getNumSamples();
    } else if constexpr (requires { input.getTotalEntryCount(); }) {
        return input.getTotalEntryCount();
    } else {
        return 0U;
    }
}

template<typename InputContainer, typename OutputContainer>
[[nodiscard]] std::expected<std::shared_ptr<OutputContainer>, PipelineError> executeFusedImpl(
        InputContainer const & input,
        std::vector<CompiledBatchStep> const & batch_steps,
        PipelineExecutionProvenance * out_provenance,
        ComputeContext const & ctx) {
    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .message = "Computation cancelled"});
    }

    using InputElement = ElementFor_t<InputContainer>;
    using OutputElement = ElementFor_t<OutputContainer>;

    PipelineOutputBuilder<OutputContainer, OutputElement> builder(
            input.getTimeFrame(),
            estimateInputElementCount(input));

    if constexpr (is_in_variant_v<std::vector<InputElement>, BatchVariant> &&
                  is_in_variant_v<std::vector<OutputElement>, BatchVariant>) {
        std::vector<TimeFrameIndex> chunk_times;
        chunk_times.reserve(kL1BatchChunkSize);

        BatchVariant batch_a = std::vector<InputElement>{};
        std::get<std::vector<InputElement>>(batch_a).reserve(kL1BatchChunkSize);
        BatchVariant batch_b;

        auto flush_chunk = [&]() -> std::expected<void, PipelineError> {
            if (chunk_times.empty()) {
                return {};
            }
            auto final_batch = runCompiledBatchSteps(batch_steps, batch_a, ctx, batch_b);
            if (!final_batch.has_value()) {
                return std::unexpected(std::move(final_batch.error()));
            }
            auto * out_vec = std::get_if<std::vector<OutputElement>>(*final_batch);
            if (out_vec == nullptr) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::OutputTypeMismatch,
                        .message = "Fused batch execution produced unexpected output type"});
            }
            builder.addBatch(chunk_times, *out_vec);
            chunk_times.clear();
            if (auto * in_vec = std::get_if<std::vector<InputElement>>(&batch_a)) {
                in_vec->clear();
            } else {
                auto & restored = batch_a.emplace<std::vector<InputElement>>();
                restored.reserve(kL1BatchChunkSize);
            }
            return {};
        };

        for (auto const & elem: input.elements()) {
            chunk_times.push_back(extractTime(elem));
            std::get<std::vector<InputElement>>(batch_a).push_back(
                    extractElement<decltype(elem), InputElement>(elem));
            if (chunk_times.size() >= kL1BatchChunkSize) {
                if (auto ok = flush_chunk(); !ok.has_value()) {
                    return std::unexpected(std::move(ok.error()));
                }
            }
        }
        if (auto ok = flush_chunk(); !ok.has_value()) {
            return std::unexpected(std::move(ok.error()));
        }
    } else {
        for (auto const & elem: input.elements()) {
            if (ctx.shouldCancel()) {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::Cancelled,
                        .message = "Computation cancelled"});
            }
            auto const time = extractTime(elem);
            InputElement const & data = extractElement<decltype(elem), InputElement>(elem);
            ElementVariant current{data};
            for (auto const & [step_name, exec_ptr]: batch_steps) {
                auto next_elem = exec_ptr->execute(step_name, current);
                if (!next_elem.has_value()) {
                    return std::unexpected(std::move(next_elem.error()));
                }
                current = std::move(*next_elem);
            }
            if (auto const * result = std::get_if<OutputElement>(&current)) {
                builder.add(time, *result);
            } else {
                return std::unexpected(PipelineError{
                        .code = PipelineErrorCode::OutputTypeMismatch,
                        .message = "Fused execution produced unexpected type"});
            }
        }
    }

    if (out_provenance != nullptr) {
        out_provenance->mapping = builder.buildElementMapping();
    }
    return builder.finalize();
}

template<typename InputContainer, typename OutputContainer>
[[nodiscard]] std::expected<std::shared_ptr<OutputContainer>, PipelineError> executeImpl(
        InputContainer const & input,
        std::vector<Segment> const & segments,
        PipelineExecutionProvenance * out_provenance,
        ComputeContext const & ctx) {
    if (segments.size() == 1 && segments[0].is_element_wise) {
        return executeFusedImpl<InputContainer, OutputContainer>(
                input, segments[0].batch_steps, out_provenance, ctx);
    }

    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .message = "Computation cancelled"});
    }

    PipelineOutputBuilder<OutputContainer, ElementFor_t<OutputContainer>> builder(
            input.getTimeFrame());

    using InputElement = ElementFor_t<InputContainer>;
    using OutputElement = ElementFor_t<OutputContainer>;

    BatchVariant time_buffer;
    bool buffer_initialized = false;

    struct FrameProvenanceRecord {
        TimeFrameIndex time{0};
        std::size_t src_flat_start{0U};
        std::uint32_t src_count{0U};
    };

    TimeFrameIndex current_time{0};
    bool first_element = true;
    std::size_t src_flat_cursor = 0U;
    std::size_t frame_src_start = 0U;
    std::uint32_t frame_input_count = 0U;
    bool all_frames_single_output = true;
    bool frames_strictly_sorted = true;
    bool any_frame_dropped = false;
    std::vector<FrameProvenanceRecord> retained_frames;

    auto process_buffer = [&](TimeFrameIndex t,
                              std::size_t src_start,
                              std::uint32_t src_count_at_t) -> std::expected<void, PipelineError> {
        if (!buffer_initialized || getBatchSize(time_buffer) == 0) {
            return {};
        }
        if (ctx.shouldCancel()) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::Cancelled,
                    .message = "Computation cancelled"});
        }

        BatchVariant current_batch = std::move(time_buffer);
        buffer_initialized = false;

        for (auto const & seg: segments) {
            if (seg.is_element_wise) {
                BatchVariant next_batch;
                std::size_t const base_idx =
                        seg.step_indices.empty() ? 0U : seg.step_indices.front();
                auto final_batch = runCompiledBatchSteps(
                        seg.batch_steps, current_batch, ctx, next_batch, base_idx);
                if (!final_batch.has_value()) {
                    return std::unexpected(std::move(final_batch.error()));
                }
                if (*final_batch != &current_batch) {
                    current_batch = std::move(**final_batch);
                }
            } else {
                auto next_grouped = seg.time_grouped_fn(current_batch);
                if (!next_grouped.has_value()) {
                    return std::unexpected(std::move(next_grouped.error()));
                }
                current_batch = std::move(*next_grouped);
            }
        }

        return std::visit(
                [&](auto const & vec) -> std::expected<void, PipelineError> {
                    using VecT = std::decay_t<decltype(vec)>;
                    using ValT = typename VecT::value_type;

                    if constexpr (std::is_same_v<ValT, OutputElement>) {
                        std::size_t const before_out = builder.size();
                        for (auto const & val: vec) {
                            builder.add(t, val);
                        }
                        std::size_t const produced = builder.size() - before_out;
                        if (out_provenance != nullptr) {
                            if (produced == 1U) {
                                if (!retained_frames.empty() && t <= retained_frames.back().time) {
                                    frames_strictly_sorted = false;
                                }
                                retained_frames.push_back(FrameProvenanceRecord{
                                        .time = t,
                                        .src_flat_start = src_start,
                                        .src_count = src_count_at_t});
                            } else if (produced == 0U) {
                                any_frame_dropped = true;
                            } else {
                                all_frames_single_output = false;
                            }
                        }
                        return {};
                    } else {
                        return std::unexpected(PipelineError{
                                .code = PipelineErrorCode::OutputTypeMismatch,
                                .message = "Pipeline output type mismatch"});
                    }
                },
                current_batch);
    };

    for (auto const & elem: input.elements()) {
        auto const time = extractTime(elem);

        if (!first_element && time != current_time) {
            if (auto ok = process_buffer(current_time, frame_src_start, frame_input_count);
                !ok.has_value()) {
                return std::unexpected(std::move(ok.error()));
            }
            frame_src_start = src_flat_cursor;
            frame_input_count = 0U;
        }

        current_time = time;
        first_element = false;
        ++src_flat_cursor;
        ++frame_input_count;

        InputElement const & data = extractElement<decltype(elem), InputElement>(elem);
        ElementVariant const val{data};

        if (!buffer_initialized) {
            time_buffer = initBatchFromElement(val);
            buffer_initialized = true;
        } else if (!pushToBatch(time_buffer, val)) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::InputTypeMismatch,
                    .message = "Type mismatch in pushToBatch"});
        }
    }

    if (buffer_initialized && getBatchSize(time_buffer) > 0) {
        if (auto ok = process_buffer(current_time, frame_src_start, frame_input_count);
            !ok.has_value()) {
            return std::unexpected(std::move(ok.error()));
        }
    }

    if (out_provenance != nullptr) {
        if (all_frames_single_output && retained_frames.size() == builder.size()) {
            if (frames_strictly_sorted && !any_frame_dropped) {
                if (src_flat_cursor == retained_frames.size()) {
                    out_provenance->mapping = Neuralyzer::Entity::Lineage::AffineBijection1To1{
                            .element_count = retained_frames.size(),
                            .src_offset = 0};
                } else {
                    std::vector<std::pair<TimeFrameIndex, std::uint32_t>> rle_counts;
                    rle_counts.reserve(retained_frames.size());
                    for (auto const & rec: retained_frames) {
                        rle_counts.emplace_back(rec.time, rec.src_count);
                    }
                    out_provenance->mapping = Neuralyzer::Entity::Lineage::TimeGroupedMapping{
                            .kind = Neuralyzer::Entity::Lineage::TimeGroupKind::AllToOneByTime,
                            .retained_src_frame_rle =
                                    Neuralyzer::Entity::Lineage::TimeGroupedMapping::
                                            encodeFrameCountsRle(rle_counts)};
                }
            } else {
                if constexpr (std::is_same_v<OutputContainer, AnalogTimeSeries>) {
                    if (!frames_strictly_sorted) {
                        std::ranges::stable_sort(
                                retained_frames,
                                {},
                                &FrameProvenanceRecord::time);
                    }
                }
                std::vector<std::pair<std::size_t, std::size_t>> dst_src_pairs;
                dst_src_pairs.reserve(src_flat_cursor);
                for (std::size_t dst_idx = 0U; dst_idx < retained_frames.size(); ++dst_idx) {
                    auto const & rec = retained_frames[dst_idx];
                    for (std::uint32_t k = 0U; k < rec.src_count; ++k) {
                        dst_src_pairs.emplace_back(
                                dst_idx,
                                rec.src_flat_start + static_cast<std::size_t>(k));
                    }
                }
                out_provenance->mapping =
                        Neuralyzer::Entity::Lineage::PiecewiseRunMap::fromIndexPairs(
                                dst_src_pairs);
            }
        } else {
            out_provenance->mapping = Neuralyzer::Entity::Lineage::TimeGroupedMapping{
                    .kind = Neuralyzer::Entity::Lineage::TimeGroupKind::AllToOneByTime,
                    .retained_src_frame_rle = {}};
        }
    }

    return builder.finalize();
}

}// namespace

// ============================================================================
// Transform Pipeline
// ============================================================================

TransformPipeline & TransformPipeline::addPreReduction(
        std::string const & reduction_name,
        std::string const & output_key) {
    ReductionStep step(reduction_name, output_key);

    auto const & registry = RangeReductionRegistry::instance();
    if (auto const * meta = registry.getMetadata(reduction_name)) {
        step.input_type = meta->input_type;
        step.output_type = meta->output_type;
        step.params_type = meta->params_type;
    }

    pre_reductions_.push_back(std::move(step));
    return *this;
}

TransformPipeline & TransformPipeline::setRangeReductionErased(
        std::string const & reduction_name,
        std::any params) {
    auto const & registry = RangeReductionRegistry::instance();
    auto const * meta = registry.getMetadata(reduction_name);

    range_reduction_ = RangeReductionStep{};
    range_reduction_->reduction_name = reduction_name;
    range_reduction_->params = std::move(params);

    if (meta != nullptr) {
        range_reduction_->input_type = meta->input_type;
        range_reduction_->output_type = meta->output_type;
        range_reduction_->params_type = meta->params_type;
    }

    return *this;
}

std::expected<TransformPipeline, PipelineError>
TransformPipeline::withBoundParameters(PipelineValueStore const & store) const {
    TransformPipeline bound = *this;

    for (std::size_t i = 0U; i < bound.steps_.size(); ++i) {
        auto & step = bound.steps_[i];
        if (step.hasBindings()) {
            auto const * element_meta = ElementRegistry::instance().getMetadata(step.transform_name);
            auto const * container_meta = ElementRegistry::instance().getContainerMetadata(step.transform_name);
            auto const params_type = element_meta     ? element_meta->params_type
                                     : container_meta ? container_meta->params_type
                                                      : std::type_index(typeid(void));
            auto bound_params = applyBindingsErased(
                    params_type,
                    step.params,
                    step.param_bindings,
                    store);
            if (!bound_params.has_value()) {
                bound_params.error().step_index = i;
                if (bound_params.error().operation_name.empty()) {
                    bound_params.error().operation_name = step.transform_name;
                }
                return std::unexpected(std::move(bound_params.error()));
            }
            step.params = std::move(bound_params->value);
        }
    }

    return bound;
}

bool TransformPipeline::isElementWiseOnly() const {
    auto const & registry = ElementRegistry::instance();
    return std::ranges::all_of(steps_, [&registry](PipelineStep const & step) {
        auto const * meta = registry.getMetadata(step.transform_name);
        return meta != nullptr && !meta->is_time_grouped;
    });
}

Neuralyzer::Entity::Lineage::CouplingStencil TransformPipeline::computeCouplingStencil() const {
    PipelineExecutionProvenance prov;
    populatePipelineStepRecipesAndStencil(*this, prov);
    return prov.stencil;
}

std::expected<BatchVariant, PipelineError> TransformPipeline::executeElementBatch(
        BatchVariant input,
        ComputeContext const & ctx,
        std::size_t const begin_step,
        std::optional<std::size_t> const end_step) const {
    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .step_index = begin_step,
                .message = "Computation cancelled"});
    }

    std::size_t const resolved_end = end_step.value_or(steps_.size());
    if (begin_step > resolved_end || resolved_end > steps_.size()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::UnsupportedOperation,
                .step_index = begin_step,
                .message = "Element batch step slice is out of bounds"});
    }
    if (begin_step == resolved_end) {
        return input;
    }

    if (hasPreReductions()) {
        if (begin_step != 0U) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnsupportedOperation,
                    .step_index = begin_step,
                    .message = "executeElementBatch() cannot apply pre-reductions when begin_step > 0"});
        }
        PipelineValueStore store;
        auto pre_ok = std::visit(
                [&](auto const & vec) -> std::expected<void, PipelineError> {
                    using ElemT = typename std::decay_t<decltype(vec)>::value_type;
                    return executePreReductions<ElemT>(pre_reductions_, std::span<ElemT const>{vec}, store);
                },
                input);
        if (!pre_ok.has_value()) {
            return std::unexpected(std::move(pre_ok.error()));
        }
        if (auto bind_ok = applyBindingsToSteps(steps_, store); !bind_ok.has_value()) {
            return std::unexpected(std::move(bind_ok.error()));
        }
    }

    std::type_index const initial_type = std::visit(
            [](auto const & vec) -> std::type_index {
                using ElemT = typename std::decay_t<decltype(vec)>::value_type;
                return std::type_index(typeid(ElemT));
            },
            input);

    auto compiled = compileElementBatchSteps(steps_, initial_type, begin_step, resolved_end);
    if (!compiled.has_value()) {
        return std::unexpected(std::move(compiled.error()));
    }

    if (compiled->steps.empty()) {
        return input;
    }

    if (getBatchSize(input) <= kL1BatchChunkSize) {
        BatchVariant scratch;
        auto final_batch =
                runCompiledBatchSteps(compiled->steps, input, ctx, scratch, begin_step);
        if (!final_batch.has_value()) {
            return std::unexpected(std::move(final_batch.error()));
        }
        return std::move(**final_batch);
    }

    return std::visit(
            [&](auto const & full_in_vec) -> std::expected<BatchVariant, PipelineError> {
                using InElem = typename std::decay_t<decltype(full_in_vec)>::value_type;
                std::size_t const total_count = full_in_vec.size();

                std::vector<InElem> init_chunk;
                init_chunk.reserve(kL1BatchChunkSize);
                BatchVariant chunk_a = std::move(init_chunk);
                BatchVariant chunk_b;

                BatchVariant accumulated_out;
                bool out_initialized = false;

                for (std::size_t offset = 0U; offset < total_count; offset += kL1BatchChunkSize) {
                    std::size_t const chunk_end = std::min(offset + kL1BatchChunkSize, total_count);
                    auto * in_chunk = std::get_if<std::vector<InElem>>(&chunk_a);
                    if (in_chunk == nullptr) {
                        in_chunk = &chunk_a.emplace<std::vector<InElem>>();
                        in_chunk->reserve(kL1BatchChunkSize);
                    } else {
                        in_chunk->clear();
                    }
                    in_chunk->insert(
                            in_chunk->end(),
                            full_in_vec.begin() + static_cast<std::ptrdiff_t>(offset),
                            full_in_vec.begin() + static_cast<std::ptrdiff_t>(chunk_end));

                    auto final_chunk = runCompiledBatchSteps(
                            compiled->steps, chunk_a, ctx, chunk_b, begin_step);
                    if (!final_chunk.has_value()) {
                        return std::unexpected(std::move(final_chunk.error()));
                    }

                    auto append_ok = std::visit(
                            [&](auto & out_chunk_vec) -> std::expected<void, PipelineError> {
                                using OutElem = typename std::decay_t<decltype(out_chunk_vec)>::value_type;
                                if (!out_initialized) {
                                    auto & dst = accumulated_out.emplace<std::vector<OutElem>>();
                                    dst.reserve(total_count);
                                    out_initialized = true;
                                }
                                auto * dst = std::get_if<std::vector<OutElem>>(&accumulated_out);
                                if (dst == nullptr) {
                                    return std::unexpected(PipelineError{
                                            .code = PipelineErrorCode::OutputTypeMismatch,
                                            .message = "Chunked batch execution changed output type across chunks"});
                                }
                                dst->insert(
                                        dst->end(),
                                        std::make_move_iterator(out_chunk_vec.begin()),
                                        std::make_move_iterator(out_chunk_vec.end()));
                                return {};
                            },
                            **final_chunk);
                    if (!append_ok.has_value()) {
                        return std::unexpected(std::move(append_ok.error()));
                    }
                }
                return accumulated_out;
            },
            input);
}

std::expected<DataTypeVariant, PipelineError> executePipeline(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        ComputeContext const & ctx) {
    return executePipelineInternal(input, pipeline, nullptr, ctx);
}

std::expected<DataTypeVariant, PipelineError> executePipelineWithProvenance(
        DataTypeVariant const & input,
        TransformPipeline const & pipeline,
        PipelineExecutionProvenance & out_provenance,
        ComputeContext const & ctx) {
    return executePipelineInternal(input, pipeline, &out_provenance, ctx);
}

template<typename InputContainer>
std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute(
        InputContainer const & input,
        PipelineExecutionProvenance * out_provenance,
        ComputeContext const & ctx) const {
    if (steps_.empty()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::EmptyPipeline,
                .message = "Pipeline has no steps"});
    }

    if (ctx.shouldCancel()) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::Cancelled,
                .message = "Computation cancelled"});
    }

    auto & registry = ElementRegistry::instance();
    using InputElement = ElementFor_t<InputContainer>;

    PipelineValueStore store;
    if (hasPreReductions()) {
        if constexpr (requires { input.getAnalogTimeSeries(); }) {
            auto data_span = input.getAnalogTimeSeries();
            if (auto ok = executePreReductions<float>(pre_reductions_, data_span, store); !ok.has_value()) {
                return std::unexpected(std::move(ok.error()));
            }
        } else if constexpr (requires { input.getData(); }) {
            auto const & data = input.getData();
            std::span<InputElement const> data_span(data.data(), data.size());
            if (auto ok = executePreReductions<InputElement>(pre_reductions_, data_span, store); !ok.has_value()) {
                return std::unexpected(std::move(ok.error()));
            }
        }
        if (auto ok = applyBindingsToSteps(steps_, store); !ok.has_value()) {
            return std::unexpected(std::move(ok.error()));
        }
    }

    std::vector<Segment> segments;
    bool is_ragged = InputContainer::DataTraits::is_ragged;
    std::type_index expected_in_type = typeid(InputElement);

    for (size_t i = 0; i < steps_.size(); ++i) {
        auto const & step = steps_[i];
        auto const * meta = registry.getMetadata(step.transform_name);
        if (!meta) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::UnknownTransform,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "Transform not found: " + step.transform_name});
        }
        if (meta->input_type != expected_in_type) {
            return std::unexpected(PipelineError{
                    .code = PipelineErrorCode::InputTypeMismatch,
                    .step_index = i,
                    .operation_name = step.transform_name,
                    .message = "Step input type mismatch for transform: " + step.transform_name});
        }

        if (meta->is_time_grouped) {
            Segment seg;
            seg.is_element_wise = false;
            seg.step_indices = {i};
            seg.input_type = meta->input_type;
            seg.output_type = meta->output_type;
            auto executor = registry.createTimeGroupedExecutor(
                    step.transform_name,
                    TypeTriple{.input_type = meta->input_type, .output_type = meta->output_type, .params_type = meta->params_type},
                    step.params);
            if (!executor.has_value()) {
                executor.error().step_index = i;
                return std::unexpected(std::move(executor.error()));
            }
            auto shared_executor = std::shared_ptr<ITimeGroupedParamExecutor const>(std::move(*executor));
            seg.time_grouped_fn = [exec = std::move(shared_executor),
                                   name = step.transform_name](BatchVariant const & input_batch)
                    -> std::expected<BatchVariant, PipelineError> {
                return exec->execute(name, input_batch);
            };
            segments.push_back(std::move(seg));

            is_ragged = !meta->produces_single_output;
        } else {
            if (!segments.empty() && segments.back().is_element_wise) {
                segments.back().step_indices.push_back(i);
                segments.back().output_type = meta->output_type;
            } else {
                Segment seg;
                seg.is_element_wise = true;
                seg.step_indices = {i};
                seg.input_type = meta->input_type;
                seg.output_type = meta->output_type;
                segments.push_back(std::move(seg));
            }
        }
        expected_in_type = meta->output_type;
    }

    for (auto & seg: segments) {
        if (seg.is_element_wise) {
            std::size_t const seg_begin = seg.step_indices.front();
            std::size_t const seg_end = seg.step_indices.back() + 1U;
            auto compiled = compileElementBatchSteps(steps_, seg.input_type, seg_begin, seg_end);
            if (!compiled.has_value()) {
                return std::unexpected(std::move(compiled.error()));
            }
            seg.batch_steps = std::move(compiled->steps);
        }
    }

    auto wrap_out = [](auto expected_ptr) -> std::expected<DataTypeVariant, PipelineError> {
        if (!expected_ptr.has_value()) {
            return std::unexpected(std::move(expected_ptr.error()));
        }
        return DataTypeVariant{std::move(*expected_ptr)};
    };

    std::type_index const final_type = segments.back().output_type;

    if (final_type == typeid(float)) {
        if (is_ragged) {
            return wrap_out(executeImpl<InputContainer, RaggedAnalogTimeSeries>(
                    input, segments, out_provenance, ctx));
        }
        return wrap_out(executeImpl<InputContainer, AnalogTimeSeries>(
                input, segments, out_provenance, ctx));
    }
    if (final_type == typeid(Mask2D)) {
        return wrap_out(executeImpl<InputContainer, MaskData>(
                input, segments, out_provenance, ctx));
    }
    if (final_type == typeid(Line2D)) {
        return wrap_out(executeImpl<InputContainer, LineData>(
                input, segments, out_provenance, ctx));
    }
    if (final_type == typeid(Point2D<float>)) {
        return wrap_out(executeImpl<InputContainer, PointData>(
                input, segments, out_provenance, ctx));
    }
    return std::unexpected(PipelineError{
            .code = PipelineErrorCode::OutputTypeMismatch,
            .message = "Unsupported output element type: " + std::string(final_type.name())});
}

template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<RaggedAnalogTimeSeries>(
        RaggedAnalogTimeSeries const &, PipelineExecutionProvenance *, ComputeContext const &) const;
template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<AnalogTimeSeries>(
        AnalogTimeSeries const &, PipelineExecutionProvenance *, ComputeContext const &) const;
template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<MaskData>(
        MaskData const &, PipelineExecutionProvenance *, ComputeContext const &) const;
template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<LineData>(
        LineData const &, PipelineExecutionProvenance *, ComputeContext const &) const;
template std::expected<DataTypeVariant, PipelineError> TransformPipeline::execute<PointData>(
        PointData const &, PipelineExecutionProvenance *, ComputeContext const &) const;

}// namespace Neuralyzer::Transforms::V2
